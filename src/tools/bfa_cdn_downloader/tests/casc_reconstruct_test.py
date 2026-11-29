#!/usr/bin/env python3
"""End-to-end test for reconstructed archive-record headers.

Gated on a real acquisition tree, because the behaviour under test is the
conversion of genuine CDN payloads:

    BFA_CASC_STAGE       staging dir with cdn/config and cdn/data
    BFA_CASC_ARCHIVE     archive hash that was acquired
    BFA_CASC_BUILD_KEY   build config CKey
    BFA_CASC_CDN_KEY     CDN config CKey
    BFA_CASC_PROBE       independent CascLib probe binary

Usage: casc_reconstruct_test.py <driver>
"""

import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from casc_orphan_ekey_test import parse_index  # noqa: E402

JENKINS_INITVAL = 0x3D6BE971


def rot(value, bits):
    return ((value << bits) | (value >> (32 - bits))) & 0xFFFFFFFF


def hashlittle(data, initval=0):
    length = len(data)
    a = b = c = (0xDEADBEEF + length + initval) & 0xFFFFFFFF
    i = 0
    while length > 12:
        a = (a + int.from_bytes(data[i:i + 4], "little")) & 0xFFFFFFFF
        b = (b + int.from_bytes(data[i + 4:i + 8], "little")) & 0xFFFFFFFF
        c = (c + int.from_bytes(data[i + 8:i + 12], "little")) & 0xFFFFFFFF
        a = (a - c) & 0xFFFFFFFF; a ^= rot(c, 4); c = (c + b) & 0xFFFFFFFF
        b = (b - a) & 0xFFFFFFFF; b ^= rot(a, 6); a = (a + c) & 0xFFFFFFFF
        c = (c - b) & 0xFFFFFFFF; c ^= rot(b, 8); b = (b + a) & 0xFFFFFFFF
        a = (a - c) & 0xFFFFFFFF; a ^= rot(c, 16); c = (c + b) & 0xFFFFFFFF
        b = (b - a) & 0xFFFFFFFF; b ^= rot(a, 19); a = (a + c) & 0xFFFFFFFF
        c = (c - b) & 0xFFFFFFFF; c ^= rot(b, 4); b = (b + a) & 0xFFFFFFFF
        length -= 12
        i += 12
    tail = bytearray(12)
    tail[:length] = data[i:]
    a = (a + int.from_bytes(tail[0:4], "little")) & 0xFFFFFFFF
    b = (b + int.from_bytes(tail[4:8], "little")) & 0xFFFFFFFF
    c = (c + int.from_bytes(tail[8:12], "little")) & 0xFFFFFFFF
    c ^= b; c = (c - rot(b, 14)) & 0xFFFFFFFF
    a ^= c; a = (a - rot(c, 11)) & 0xFFFFFFFF
    b ^= a; b = (b - rot(a, 25)) & 0xFFFFFFFF
    c ^= b; c = (c - rot(b, 16)) & 0xFFFFFFFF
    a ^= c; a = (a - rot(c, 4)) & 0xFFFFFFFF
    b ^= a; b = (b - rot(a, 14)) & 0xFFFFFFFF
    c ^= b; c = (c - rot(b, 24)) & 0xFFFFFFFF
    return c


def run_driver(driver, staging, storage, archive, build_key, cdn_key):
    return subprocess.run(
        [driver, "--reconstruct", "--synthetic", staging, storage,
         archive, build_key, cdn_key],
        capture_output=True, text=True)


def main():
    if len(sys.argv) < 2:
        print("usage: casc_reconstruct_test.py <driver>")
        return 2

    driver = sys.argv[1]
    stage = os.environ.get("BFA_CASC_STAGE", "")
    archive = os.environ.get("BFA_CASC_ARCHIVE", "")
    build_key = os.environ.get("BFA_CASC_BUILD_KEY", "")
    cdn_key = os.environ.get("BFA_CASC_CDN_KEY", "")
    probe = os.environ.get("BFA_CASC_PROBE", "")

    if not (stage and archive and build_key and cdn_key and probe and
            os.path.isdir(stage)):
        print("[SKIP] reconstructed-record test (acquisition tree is not "
              "available)")
        return 0

    failures = 0

    def check(condition, name):
        nonlocal failures
        if condition:
            print("[PASS] " + name)
        else:
            failures += 1
            print("[FAIL] " + name)

    work = tempfile.mkdtemp(prefix="bfa-casc-recon-")
    storage_a = os.path.join(work, "storage-a")
    storage_b = os.path.join(work, "storage-b")

    first = run_driver(
        driver, stage, storage_a, archive, build_key, cdn_key)
    check(first.returncode == 0 and "state=complete" in first.stdout,
          "reconstruction run completes")
    if first.returncode != 0:
        print(first.stdout[-2000:])
        print(first.stderr[-2000:])
        shutil.rmtree(work, ignore_errors=True)
        return 1

    manifest = json.load(open(os.path.join(
        storage_a, "storage-manifest.json")))
    records = manifest["reconstructed"]["records"]
    check(manifest["storage_kind"].startswith(
              "CascLib-compatible reconstructed-header storage"),
          "manifest labels reconstructed-header storage")
    check(len(records) > 0 and
          manifest["reconstructed"]["written"] == len(records),
          "manifest counts every reconstructed record")
    check(manifest["reconstructed"]["rejected_identity"] > 0,
          "identity-less records are counted as rejected")

    source = {}
    for name in os.listdir(os.path.join(
            stage, "cdn", "data", archive[0:2], archive[2:4])):
        if name == archive:
            source["payload"] = open(os.path.join(
                stage, "cdn", "data", archive[0:2], archive[2:4],
                archive), "rb").read()

    archive_path = os.path.join(storage_a, "Data", "data", "data.000")
    data = open(archive_path, "rb").read()

    headers_ok = 0
    payloads_ok = 0
    for record in records[:200]:
        offset = record["offset"]
        size = record["local_record_size"]
        blob = data[offset:offset + size]
        if len(blob) != size:
            continue
        declared = struct.unpack_from("<I", blob, 16)[0]
        jenkins = blte_jenkins_ok(blob)
        if (blob[0:16][::-1].hex() == record["ekey"] and
                declared == size and blob[20] == 0 and blob[21] == 0 and
                jenkins and blob[26:30] == b"\x00" * 4):
            headers_ok += 1
        start = record["source_offset"]
        original = source["payload"][start:start + record["cdn_encoded_size"]]
        if blob[30:] == original:
            payloads_ok += 1

    check(headers_ok == len(records[:200]),
          "every sampled header carries EKey, size, flags, Jenkins and a "
          "zero checksum")
    check(payloads_ok == len(records[:200]),
          "payload after byte 30 is byte-identical to the CDN object")

    indexed = []
    for bucket in range(16):
        path = os.path.join(
            storage_a, "Data", "data", "%02x00000001.idx" % bucket)
        indexed.extend(parse_index(path))
    check(len(indexed) >= len(records),
          "every reconstructed record is indexed")

    keys = [record["ckey"] for record in records[:40]]
    probe_run = subprocess.run(
        [probe, storage_a] + keys, capture_output=True, text=True)
    check(probe_run.stdout.startswith("OPEN_OK "),
          "CascLib opens the reconstructed storage")
    readable = [line for line in probe_run.stdout.splitlines()
                if " ok size=" in line]
    check(len(readable) == len(keys),
          "CascLib reads every sampled record")
    check(len(readable) == len(keys) and
          all(("md5=" + key) in line
              for key, line in zip(keys, readable)),
          "every decoded MD5 equals its CKey")

    second = run_driver(
        driver, stage, storage_b, archive, build_key, cdn_key)
    check(second.returncode == 0, "second run succeeds")
    check(digest(storage_a) == digest(storage_b),
          "repeated runs produce byte-identical storage trees")

    shutil.rmtree(work, ignore_errors=True)

    if failures:
        print("CASC RECONSTRUCTION TEST FAILED (%d)" % failures)
        return 1
    print("ALL CASC RECONSTRUCTION CHECKS PASSED")
    return 0


def blte_jenkins_ok(blob):
    return hashlittle(blob[:22], JENKINS_INITVAL) == \
        struct.unpack_from("<I", blob, 22)[0]


def digest(root):
    value = hashlib.sha256()
    for dirpath, _dirs, files in os.walk(root):
        for name in sorted(files):
            if name == "storage-manifest.json":
                continue
            path = os.path.join(dirpath, name)
            value.update(os.path.relpath(path, root).encode())
            with open(path, "rb") as handle:
                value.update(handle.read())
    return value.hexdigest()


if __name__ == "__main__":
    sys.exit(main())
