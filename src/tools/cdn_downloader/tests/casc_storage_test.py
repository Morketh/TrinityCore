#!/usr/bin/env python3
"""End-to-end test for the local CASC storage writer.

Builds a synthetic acquisition staging tree (CDN-style archive payloads
with 30-byte header spans plus their structurally valid archive
indexes), runs materializeCascStorage() through the test driver, and
verifies the produced storage independently:

  - all 16 V2 bucket files are written with valid guards;
  - every planned record is present in the index with the exact
    (archive, offset, size) it was copied from;
  - the bytes at each storage offset are byte-identical to the acquired
    archive bytes;
  - two runs over identical input produce byte-identical trees.

The guard hashes are recomputed here with an independent implementation
of Jenkins lookup3, so the check does not trust the writer's own
verifier.

Usage: casc_storage_test.py <casc_storage_driver>
"""

import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ROOT)

import fixture_server  # noqa: E402  (shared index/BLTE builders)

BUCKETS = 16
HEADER_AREA = 8 + 16 + 8


def rot(value, bits):
    return ((value << bits) | (value >> (32 - bits))) & 0xFFFFFFFF


def hashlittle2(data, pc=0, pb=0):
    """Byte-wise Jenkins lookup3 hashlittle2 (independent port)."""
    length = len(data)
    a = b = c = (0xDEADBEEF + length + pc) & 0xFFFFFFFF
    c = (c + pb) & 0xFFFFFFFF
    pos = 0

    while length - pos > 12:
        a = (a + struct.unpack_from("<I", data, pos)[0]) & 0xFFFFFFFF
        b = (b + struct.unpack_from("<I", data, pos + 4)[0]) & 0xFFFFFFFF
        c = (c + struct.unpack_from("<I", data, pos + 8)[0]) & 0xFFFFFFFF
        a, b, c = mix(a, b, c)
        pos += 12

    tail = data[pos:]
    if tail:
        chunk = tail + b"\x00" * (12 - len(tail))
        a = (a + struct.unpack_from("<I", chunk, 0)[0]) & 0xFFFFFFFF
        b = (b + struct.unpack_from("<I", chunk, 4)[0]) & 0xFFFFFFFF
        c = (c + struct.unpack_from("<I", chunk, 8)[0]) & 0xFFFFFFFF
        a, b, c = final(a, b, c)

    return c, b


def mix(a, b, c):
    a = (a - c) & 0xFFFFFFFF
    a ^= rot(c, 4)
    c = (c + b) & 0xFFFFFFFF
    b = (b - a) & 0xFFFFFFFF
    b ^= rot(a, 6)
    a = (a + c) & 0xFFFFFFFF
    c = (c - b) & 0xFFFFFFFF
    c ^= rot(b, 8)
    b = (b + a) & 0xFFFFFFFF
    a = (a - c) & 0xFFFFFFFF
    a ^= rot(c, 16)
    c = (c + b) & 0xFFFFFFFF
    b = (b - a) & 0xFFFFFFFF
    b ^= rot(a, 19)
    a = (a + c) & 0xFFFFFFFF
    c = (c - b) & 0xFFFFFFFF
    c ^= rot(b, 4)
    b = (b + a) & 0xFFFFFFFF
    return a, b, c


def final(a, b, c):
    c ^= b
    c = (c - rot(b, 14)) & 0xFFFFFFFF
    a ^= c
    a = (a - rot(c, 11)) & 0xFFFFFFFF
    b ^= a
    b = (b - rot(a, 25)) & 0xFFFFFFFF
    c ^= b
    c = (c - rot(b, 16)) & 0xFFFFFFFF
    a ^= c
    a = (a - rot(c, 4)) & 0xFFFFFFFF
    b ^= a
    b = (b - rot(a, 14)) & 0xFFFFFFFF
    c ^= b
    c = (c - rot(b, 24)) & 0xFFFFFFFF
    return a, b, c


def make_header_span(ekey, payload):
    blte = fixture_server.make_blte(payload)
    encoded_size = 30 + len(blte)
    head = bytearray()
    head += ekey
    head += struct.pack("<I", encoded_size)
    head += bytes([1, 0])
    head += struct.pack("<I", hashlittle2(bytes(head[:22]))[0])
    head += b"\x00" * 4
    if len(head) != 30:
        raise AssertionError("header span must be 30 bytes")
    return bytes(head) + blte


def hex_pair_path(archive_hash):
    return os.path.join(
        archive_hash[0:2], archive_hash[2:4], archive_hash)


def store_staging(staging, archive_hash, payload, index_data):
    base = os.path.join(staging, "cdn", "data",
                        hex_pair_path(archive_hash))
    os.makedirs(os.path.dirname(base), exist_ok=True)
    with open(base, "wb") as handle:
        handle.write(payload)
    with open(base + ".index", "wb") as handle:
        handle.write(index_data)


def build_archive(records, pad=0):
    """Returns (payload, index, name, [(offset, size, ekey)])."""
    payload = b"\x00" * pad
    entries = []

    for ekey, data in records:
        offset = len(payload)
        payload += data
        entries.extend([(ekey, len(data), offset)])

    index_data = fixture_server.make_archive_index(entries)
    name = hashlib.md5(index_data[-0x1C:]).hexdigest()
    return payload, index_data, name, entries


def parse_index(path, bucket):
    with open(path, "rb") as handle:
        data = handle.read()

    if len(data) < HEADER_AREA:
        raise AssertionError("index shorter than header area")

    block_size, block_hash = struct.unpack_from("<II", data, 0)
    if block_size != 16:
        raise AssertionError("bad header block size")

    if hashlittle2(data[8:24])[0] != block_hash:
        raise AssertionError("header guard mismatch")

    header = data[8:24]
    version = struct.unpack_from("<H", header, 0)[0]
    if version != 7 or header[2] != bucket:
        raise AssertionError("bad header fields")

    if header[4:8] != bytes([4, 5, 9, 30]):
        raise AssertionError("unexpected field lengths")

    if data[24:32] != b"\x00" * 8:
        raise AssertionError("padding not zero")

    size, digest = struct.unpack_from("<II", data, HEADER_AREA)

    if size == 0:
        if len(data) < 0x7820:
            raise AssertionError("empty bucket is not 0x7820 bytes")
        return []

    if size % 18 != 0 or HEADER_AREA + 8 + size > len(data):
        raise AssertionError("bad entry block")

    entries = []
    high = low = 0

    for position in range(0, size, 18):
        high, low = hashlittle2(
            data[HEADER_AREA + 8 + position:HEADER_AREA + 8 + position + 18],
            high, low)
    if high != digest:
        raise AssertionError("entry guard mismatch")

    for position in range(0, size, 18):
        raw = data[HEADER_AREA + 8 + position:HEADER_AREA + 8 + position + 18]
        storage_offset = int.from_bytes(raw[9:14], "big")
        entries.append({
            "key": raw[0:9],
            "archive": storage_offset >> 30,
            "offset": storage_offset & ((1 << 30) - 1),
            "size": struct.unpack_from("<I", raw, 14)[0],
        })

    return entries


def main():
    if len(sys.argv) < 2:
        print("usage: casc_storage_test.py <casc_storage_driver>")
        return 2

    driver = sys.argv[1]
    failures = 0

    def check(condition, name):
        nonlocal failures
        if condition:
            print("[PASS] " + name)
        else:
            failures += 1
            print("[FAIL] " + name)

    work = tempfile.mkdtemp(prefix="bfa-casc-storage-")
    staging = os.path.join(work, "staging")

    ekey0 = bytes.fromhex("11" * 16)
    ekey1 = bytes.fromhex("22" * 16)
    ekey2 = bytes.fromhex("33" * 16)
    ekey3 = bytes.fromhex("44" * 16)

    record0 = make_header_span(ekey0, b"record-zero-" + b"A" * 41)
    record1 = make_header_span(ekey1, b"record-one-" + b"B" * 29)
    record2 = make_header_span(ekey2, b"record-two-" + b"C" * 63)
    record3 = make_header_span(ekey3, b"record-three-" + b"D" * 17)

    payload0, index0, name0, entries0 = build_archive(
        [(ekey0, record0), (ekey1, record1)])
    payload1, index1, name1, entries1 = build_archive(
        [(ekey2, record2), (ekey3, record3)], pad=64)

    store_staging(staging, name0, payload0, index0)
    store_staging(staging, name1, payload1, index1)

    storage_a = os.path.join(work, "storage-a")
    storage_b = os.path.join(work, "storage-b")

    command = [
        driver, staging, storage_a, name0 + "," + name1,
        "aa" * 16, "bb" * 16, ekey0.hex(), ekey2.hex(),
    ]

    result = subprocess.run(command, capture_output=True, text=True)
    print(result.stdout.strip())

    if result.returncode != 0:
        print(result.stderr.strip())
        print("[FAIL] driver run 1")
        return 1

    check("state=complete" in result.stdout, "storage is complete")
    check("records_written=4" in result.stdout, "four records written")
    check("archives_written=2" in result.stdout, "two data archives written")
    check("index_files=16" in result.stdout, "all 16 bucket files written")
    check("metadata_complete=true" in result.stdout,
          "well-known metadata records detected")

    data_dir = os.path.join(storage_a, "Data", "data")
    check(os.path.isfile(os.path.join(storage_a, ".build.info")),
          ".build.info written")

    expected = [
        (0, name0, entries0),
        (1, name1, entries1),
    ]

    for archive_index, archive_name, entries in expected:
        archive_path = os.path.join(data_dir, "data.%03u" % archive_index)
        check(os.path.isfile(archive_path),
              "data.%03u written" % archive_index)

        parsed = []
        for bucket in range(BUCKETS):
            path = os.path.join(data_dir, "%02x00000001.idx" % bucket)
            if not os.path.isfile(path):
                check(False, "bucket %02x index written" % bucket)
                continue
            parsed.extend(parse_index(path, bucket))

        by_key = {}
        for entry in parsed:
            by_key.setdefault(entry["key"], []).append(entry)

        with open(archive_path, "rb") as handle:
            archive_bytes = handle.read()

        for key, size, offset in entries:
            matches = by_key.get(key[0:9], [])
            if len(matches) != 1:
                check(False, "index entry for %s" % key.hex()[0:8])
                continue
            entry = matches[0]
            ok = (
                entry["archive"] == archive_index
                and entry["offset"] == offset
                and entry["size"] == size
                and archive_bytes[offset:offset + size]
                == (payload0 if archive_index == 0 else payload1)
                [offset:offset + size]
            )
            check(ok, "record %s copied verbatim at offset %d"
                  % (key.hex()[0:8], offset))

    command[2] = storage_b
    second = subprocess.run(command, capture_output=True, text=True)
    check(second.returncode == 0, "driver run 2 succeeded")

    def tree_digest(root):
        digest = hashlib.sha256()
        for dirpath, _dirnames, filenames in os.walk(root):
            for name in sorted(filenames):
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, root)
                digest.update(rel.encode())
                with open(path, "rb") as handle:
                    digest.update(handle.read())
        return digest.hexdigest()

    check(tree_digest(storage_a) == tree_digest(storage_b),
          "two runs produce byte-identical storage trees")

    shutil.rmtree(work, ignore_errors=True)

    if failures != 0:
        print("CASC STORAGE TEST FAILED (%d failures)" % failures)
        return 1

    print("ALL CASC STORAGE WRITER CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
