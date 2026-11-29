#!/usr/bin/env python3
"""Regression test for the 18/20 CascLib readback discrepancy.

A local CASC storage can index a record whose EKey has no ENCODING
entry.  CascLib resolves every file identity through ENCODING, so such
a record is indexed but unreadable -- it reports ERROR_FILE_NOT_FOUND
for that EKey while opening the storage normally.  That is reader
behaviour, not a writer defect: the writer must keep the record.

Gate:  BFA_CASC_FIXTURE_BASELINE  decoded Data/config of the build
       BFA_CASC_ORPHAN_STORAGE   storage containing the sampled records

Run:   casc_orphan_ekey_test.py <driver|-> <probe>
"""

import glob
import hashlib
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

METADATA_EKEYS = {
    "b2160999f673e4bd395502a1ace055e6",
    "53d56e3aa27aeace3a67f7aa68955326",
    "9ae1d336c6a89110418bb8d1cdea70f4",
    "d8a97fb079402c2692376e2c7bd360bc",
    "cd9d4178e747f8ec8995545fabeb108a",
}


def config_dir(root):
    """Accept either a storage root or a decoded Data/config directory."""
    candidate = os.path.join(root, "Data", "config")
    return candidate if os.path.isdir(candidate) else root


def parse_index(path):
    data = open(path, "rb").read()
    size = struct.unpack_from("<I", data, 32)[0]
    entries = []
    for pos in range(0, size, 18):
        raw = data[40 + pos:40 + pos + 18]
        storage = int.from_bytes(raw[9:14], "big")
        entries.append({
            "key": raw[0:9].hex(),
            "archive": storage >> 30,
            "offset": storage & ((1 << 30) - 1),
            "size": struct.unpack_from("<I", raw, 14)[0],
        })
    return entries


def load_encoding(path):
    data = open(path, "rb").read()
    ckey_size = data[3]
    ekey_size = data[4]
    ckey_kb = struct.unpack_from(">H", data, 5)[0]
    ckey_pages = struct.unpack_from(">I", data, 9)[0]
    espec = struct.unpack_from(">I", data, 18)[0]
    ckey_index = 22 + espec
    pages_off = ckey_index + ckey_pages * (ckey_size + 16)
    entries = {}
    for page_no in range(ckey_pages):
        page = data[pages_off + page_no * ckey_kb * 1024:
                    pages_off + (page_no + 1) * ckey_kb * 1024]
        pos = 0
        while pos < len(page):
            count = page[pos]
            if count == 0:
                break
            size = 1 + 5 + ckey_size + count * ekey_size
            if pos + size > len(page):
                break
            ckey = page[pos + 6:pos + 6 + ckey_size].hex()
            decoded = int.from_bytes(page[pos + 1:pos + 6], "big")
            for index in range(count):
                start = pos + 6 + ckey_size + index * ekey_size
                entries[page[start:start + ekey_size].hex()] = (ckey, decoded)
            pos += size
    return entries


def main():
    if len(sys.argv) < 3:
        print("usage: casc_orphan_ekey_test.py <driver> <probe>")
        return 2

    probe = sys.argv[2]
    baseline = os.environ.get("BFA_CASC_FIXTURE_BASELINE", "")
    storage = os.environ.get("BFA_CASC_ORPHAN_STORAGE", "")

    if not baseline or not storage or not os.path.isdir(storage):
        print("[SKIP] orphan EKey test (fixture or storage unavailable)")
        return 0

    encoding = load_encoding(os.path.join(
        config_dir(baseline), "48", "5d",
        "485da9fb0a171844c36d9df7c8e7beb9"))

    entries = []
    for path in sorted(glob.glob(os.path.join(storage, "Data", "data", "*.idx"))):
        entries.extend(parse_index(path))

    prefixes = [entry["key"] for entry in entries]
    failures = 0

    def check(condition, name):
        nonlocal failures
        if condition:
            print("[PASS] " + name)
        else:
            failures += 1
            print("[FAIL] " + name)

    check(len(prefixes) == len(set(prefixes)),
          "every indexed EKey prefix is unique (no silent collision)")

    file_entries = [entry for entry in entries
                    if entry["key"] not in {k[:18] for k in METADATA_EKEYS}]
    check(len(file_entries) == 20,
          "the fixture indexes all 20 sampled file records")

    resolvable = [entry for entry in entries
                  if any(ekey.startswith(entry["key"]) for ekey in encoding)]
    orphans = [entry for entry in entries if entry not in resolvable]

    file_resolvable = [entry for entry in resolvable
                       if entry["key"] not in
                       {k[:18] for k in METADATA_EKEYS}]
    check(len(file_resolvable) == 18,
          "18 of the 20 file records have an encoding-table identity")
    check(len(orphans) == 3,
          "three indexed records have no encoding identity "
          "(2 file records + ENCODING itself)")

    full_keys = []
    for entry in resolvable:
        for ekey in encoding:
            if ekey.startswith(entry["key"]):
                full_keys.append(ekey)
                break

    run = subprocess.run(
        [probe, "--ekey", storage] + full_keys,
        capture_output=True, text=True)
    check(run.stdout.startswith("OPEN_OK "),
          "CascLib opens the storage")
    readable = [line for line in run.stdout.splitlines()
                if " ok size=" in line]
    check(len(readable) == len(resolvable),
          "CascLib reads every record that has an encoding identity")

    archive = open(os.path.join(
        storage, "Data", "data", "data.000"), "rb").read()
    valid = 0
    for entry in file_entries:
        record = archive[entry["offset"]:entry["offset"] + entry["size"]]
        declared = struct.unpack_from("<I", record, 16)[0]
        if declared == entry["size"] and record[30:34] == b"BLTE":
            valid += 1
    check(valid == 20,
          "all 20 file records are valid local records")

    orphan_keys = [entry["key"] for entry in orphans
                   if entry["key"] not in
                   {k[:18] for k in METADATA_EKEYS}]
    probe_orphans = subprocess.run(
        [probe, "--ekey", storage] + [key + "0" * 14 for key in orphan_keys],
        capture_output=True, text=True)
    not_found = [line for line in probe_orphans.stdout.splitlines()
                 if "FAILED_OPEN err=2" in line]
    check(len(not_found) == 2,
          "CascLib reports both orphan file EKeys as not found")

    if failures:
        print("CASC ORPHAN TEST FAILED (%d)" % failures)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
