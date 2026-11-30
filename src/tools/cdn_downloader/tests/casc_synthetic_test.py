#!/usr/bin/env python3
"""End-to-end test for the synthetic loose-object record path.

Requires a real acquisition baseline (the five encoded metadata objects
plus their decoded copies) and the independent CascLib probe:

  casc_synthetic_test.py <driver> <probe> <baseline-data-config>

The baseline directory must contain:
  Data/config/<xx>/<yy>/<ckey>          decoded build/cdn config and
                                        encoding/root/install/download/size
  Data/config/encoded/<xx>/<yy>/<ekey>  the encoded CDN objects

The test builds a staging tree, runs the production writer through the
test driver, then verifies the produced storage with the writer's own
index parser and with CascLib.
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

METADATA = [
    ("encoding", "485da9fb0a171844c36d9df7c8e7beb9",
     "b2160999f673e4bd395502a1ace055e6"),
    ("root", "562e83d1fa3d16f479feaccfa5bb71b0",
     "53d56e3aa27aeace3a67f7aa68955326"),
    ("download", "31f23383fcceab23624855971bd15dcc",
     "9ae1d336c6a89110418bb8d1cdea70f4"),
    ("install", "aec322c1a02af5246c3f20a3d383d2a3",
     "d8a97fb079402c2692376e2c7bd360bc"),
    ("size", "409c6feba4aeb60f973de3b9f810b77a",
     "cd9d4178e747f8ec8995545fabeb108a"),
]
BUILD_KEY = "01d99c975c422649fc50589978c9f90f"
CDN_KEY = "245f00b65d6d6c7cc7c52bab5c9e600c"


def config_dir(root):
    """Accept either a storage root or a decoded Data/config directory."""
    candidate = os.path.join(root, "Data", "config")
    return candidate if os.path.isdir(candidate) else root


def link_file(source, target):
    os.makedirs(os.path.dirname(target), exist_ok=True)
    os.symlink(source, target)


def build_staging(root, baseline):
    for ckey in [BUILD_KEY, CDN_KEY] + [c for _, c, _ in METADATA]:
        link_file(
            os.path.join(baseline, ckey[0:2], ckey[2:4], ckey),
            os.path.join(root, cdn_config_path(ckey)))
    for _, _, ekey in METADATA:
        link_file(
            os.path.join(baseline, "encoded", ekey[0:2], ekey[2:4], ekey),
            os.path.join(root, "cdn", "data", ekey[0:2], ekey[2:4], ekey))


def cdn_config_path(ckey):
    return os.path.join("cdn", "config", ckey[0:2], ckey[2:4], ckey)


def run_driver(driver, staging, storage):
    return subprocess.run(
        [driver, "--synthetic", staging, storage, "", BUILD_KEY, CDN_KEY],
        capture_output=True, text=True)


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


def tree_digest(root):
    """Digest of everything except the timestamped manifest."""
    digest = hashlib.sha256()
    for dirpath, _dirs, files in os.walk(root):
        for name in sorted(files):
            if name == "storage-manifest.json":
                continue
            path = os.path.join(dirpath, name)
            digest.update(os.path.relpath(path, root).encode())
            with open(path, "rb") as handle:
                digest.update(handle.read())
    return digest.hexdigest()


def main():
    if len(sys.argv) < 4:
        print("usage: casc_synthetic_test.py <driver> <probe> <baseline>")
        return 2

    driver, probe, baseline = sys.argv[1:4]
    baseline = config_dir(baseline)

    if not os.path.isdir(baseline):
        print("[SKIP] synthetic-header test (baseline not available)")
        return 0

    failures = 0

    def check(condition, name):
        nonlocal failures
        if condition:
            print("[PASS] " + name)
        else:
            failures += 1
            print("[FAIL] " + name)

    work = tempfile.mkdtemp(prefix="bfa-casc-synth-")
    staging = os.path.join(work, "staging")
    storage_a = os.path.join(work, "storage-a")
    storage_b = os.path.join(work, "storage-b")

    build_staging(staging, baseline)

    first = run_driver(driver, staging, storage_a)
    ok = first.returncode == 0 and "state=complete" in first.stdout
    check(ok, "synthetic build completes")
    if not ok:
        print(first.stdout)
        print(first.stderr)
        shutil.rmtree(work, ignore_errors=True)
        return 1

    check("records_written=5" in first.stdout,
          "five synthetic records written")
    check("metadata_complete=true" in first.stdout,
          "metadata completeness asserted")

    manifest = json.load(open(os.path.join(
        storage_a, "storage-manifest.json")))
    check("synthetic-header" in manifest.get("storage_kind", ""),
          "manifest labels the storage as synthetic-header")
    check(manifest["synthetic"]["written"] == 5,
          "manifest counts five synthetic records")
    check("native" not in manifest.get("storage_kind", "").lower(),
          "manifest makes no native-compatibility claim")
    for record in manifest["synthetic"]["records"]:
        check(record["checksum"] == "00000000" and
              "unavailable" in record["checksum_status"],
              "checksum zeroed and documented for " + record["role"])
        check(record["field_14"] == 0 and record["field_15"] == 0,
              "header flags zero for " + record["role"])
        check(record["jenkins"] == "verified",
              "jenkins verified for " + record["role"])

    data_dir = os.path.join(storage_a, "Data", "data")
    entries = {}
    for bucket in range(16):
        path = os.path.join(data_dir, "%02x00000001.idx" % bucket)
        for entry in parse_index(path):
            entries[entry["key"]] = entry

    archive = open(os.path.join(data_dir, "data.000"), "rb").read()
    for role, ckey, ekey in METADATA:
        entry = entries.get(ekey[:18])
        if entry is None:
            check(False, "index entry for " + role)
            continue
        record = archive[entry["offset"]:entry["offset"] + entry["size"]]
        encoded_size = struct.unpack_from("<I", record, 16)[0]
        header_ok = (
            record[0:16][::-1].hex() == ekey
            and encoded_size == entry["size"]
            and record[20] == 0 and record[21] == 0
            and record[26:30] == b"\x00" * 4
        )
        check(header_ok, "synthetic header fields for " + role)
        check(record[30:34] == b"BLTE",
              "payload starts with BLTE after the synthetic header for " +
              role)
        source = os.path.join(
            baseline, "encoded", ekey[0:2], ekey[2:4], ekey)
        check(record[30:] == open(source, "rb").read(),
              "payload is the exact encoded CDN object for " + role)

    probe_run = subprocess.run(
        [probe, storage_a] + [c for _, c, _ in METADATA],
        capture_output=True, text=True)
    check(probe_run.returncode == 0 and
          probe_run.stdout.startswith("OPEN_OK "),
          "CascLib opens the synthetic-header storage")
    for role, ckey, _ in METADATA:
        line = [l for l in probe_run.stdout.splitlines()
                if l.startswith(ckey)]
        check(line and "ok size=" in line[0] and
              ("md5=" + ckey) in line[0],
              "CascLib reads " + role + " with decoded MD5 == CKey")

    second = run_driver(driver, staging, storage_b)
    check(second.returncode == 0,
          "second synthetic run succeeds")
    check(tree_digest(storage_a) == tree_digest(storage_b),
          "repeated runs produce byte-identical storage trees")

    manifest_b = json.load(open(os.path.join(
        storage_b, "storage-manifest.json")))
    manifest_a_copy = dict(manifest)
    manifest_b_copy = dict(manifest_b)
    for key in ("generated_utc", "storage_directory"):
        manifest_a_copy.pop(key, None)
        manifest_b_copy.pop(key, None)
    check(manifest_a_copy == manifest_b_copy,
          "manifests differ only in timestamp and output path")

    # Negative: a corrupted encoded object must be rejected and must not
    # publish a data archive.
    corrupt_staging = os.path.join(work, "staging-corrupt")
    shutil.copytree(staging, corrupt_staging, symlinks=True)
    size_object = os.path.join(
        corrupt_staging, "cdn", "data", METADATA[4][2][0:2],
        METADATA[4][2][2:4], METADATA[4][2])
    os.unlink(size_object)
    payload = bytearray(open(
        os.path.join(baseline, "encoded", METADATA[4][2][0:2],
                     METADATA[4][2][2:4], METADATA[4][2]), "rb").read())
    payload[20] ^= 0xFF
    open(size_object, "wb").write(payload)
    corrupt_storage = os.path.join(work, "storage-corrupt")
    corrupt = run_driver(driver, corrupt_staging, corrupt_storage)
    check(corrupt.returncode != 0 and
          not os.path.exists(os.path.join(
              corrupt_storage, "Data", "data", "data.000")),
          "corrupted loose object is rejected before any archive is written")

    shutil.rmtree(work, ignore_errors=True)

    if failures:
        print("CASC SYNTHETIC TEST FAILED (%d)" % failures)
        return 1

    print("ALL CASC SYNTHETIC-HEADER CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
