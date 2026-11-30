"""Verify the extraction manifest against the files on disk.

Checks, per record: file exists, size matches the manifest, MD5 of the file equals
the recorded CKey. Writes verification-report.json. Never modifies extracted files.
"""

import hashlib
import json
import os
import sys

ROOT = "/home/admiral/Games/TWW-63704-recovered"
MANIFEST = os.path.join(ROOT, "extraction-manifest.json")
BLOCKS = os.path.join(ROOT, "Data", "blocks")
REPORT = os.path.join(ROOT, "verification-report.json")


def main():
    with open(MANIFEST, encoding="utf-8") as handle:
        manifest = json.load(handle)
    items = manifest["items"]
    print("manifest items: %d, declared bytes: %d" % (len(items), manifest["bytes"]))

    ok = 0
    missing = []
    size_bad = []
    hash_bad = []
    total_bytes = 0
    by_container = {}

    for index, item in enumerate(items):
        path = os.path.join(BLOCKS, item["ckey"] + ".bin")
        if not os.path.exists(path):
            missing.append(item["ckey"])
            continue
        actual_size = os.path.getsize(path)
        if actual_size != item["size"]:
            size_bad.append({"ckey": item["ckey"], "expected": item["size"], "actual": actual_size})
            continue
        digest = hashlib.md5()
        with open(path, "rb") as handle:
            while True:
                chunk = handle.read(1024 * 1024)
                if not chunk:
                    break
                digest.update(chunk)
        if digest.hexdigest() != item["ckey"]:
            hash_bad.append(item["ckey"])
            continue
        ok += 1
        total_bytes += actual_size
        name = item["container"]
        entry = by_container.setdefault(name, {"files": 0, "bytes": 0})
        entry["files"] += 1
        entry["bytes"] += actual_size
        if index % 4000 == 0 and index:
            print("  verified %d..." % index, flush=True)

    report = {
        "manifest_items": len(items),
        "declared_bytes": manifest["bytes"],
        "verified": ok,
        "verified_bytes": total_bytes,
        "missing": len(missing),
        "size_mismatch": len(size_bad),
        "hash_mismatch": len(hash_bad),
        "by_container": by_container,
        "sample_missing": missing[:10],
        "sample_size_bad": size_bad[:10],
        "sample_hash_bad": hash_bad[:10],
    }
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(report, handle, indent=1)

    print("\nverified:        %d" % ok)
    print("verified bytes:  %d" % total_bytes)
    print("missing:         %d" % len(missing))
    print("size mismatch:   %d" % len(size_bad))
    print("hash mismatch:   %d" % len(hash_bad))
    for name, entry in sorted(by_container.items()):
        print("  %s: %d files, %d bytes" % (name, entry["files"], entry["bytes"]))
    print("report: %s" % REPORT)
    if missing or size_bad or hash_bad:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
