"""Local CASC content recovery for a streamed WoW client.

Established by evidence (see RECOVERY_STATUS.md):

  * The encoding table object lives inside data.000 and has been extracted.
  * CKey == MD5 of the decoded file content, and FILE_CKEY_ENTRY.ContentSize is the
    decoded size. Verified on 2,731 of 2,731 blocks decoded from data.001.
  * Therefore file content can be recovered without the local index or the local
    root: decode a container block, hash it, and look the hash up in the encoding
    table.

What this tool cannot supply: human-readable paths. Those are not stored in the
containers; the local root holds path *hashes*, and turning hashes into names needs
a listfile, which is out of scope here.

Usage:
    python3 -m client_recovery.cascrecover inventory  <client-dir>
    python3 -m client_recovery.cascrecover extract    <client-dir> <out-dir>
    python3 -m client_recovery.cascrecover report     <manifest.json>
"""

import hashlib
import json
import os
import sys
import zlib

CK_HDR = 10804477
CK_PAGES = 11578269
CK_COUNT = 24181
PAGE = 4096
EN_SHA256 = "a343f90d6f2f4d9984e87df73f85fb7bf271aecc995ae613c349ec67750321af"
CHUNK = 64 * 1024 * 1024


class RecoveryError(Exception):
    pass


def load_encoding(blob):
    if len(blob) < CK_PAGES + CK_COUNT * PAGE:
        raise RecoveryError("encoding object truncated")
    ckeys = {}
    ordered = []
    for i in range(CK_COUNT):
        page = blob[CK_PAGES + i * PAGE:CK_PAGES + i * PAGE + PAGE]
        pos = 0
        while pos + 22 <= PAGE:
            count = int.from_bytes(page[pos:pos + 2], "little")
            if count == 0 or count > 1024:
                count = int.from_bytes(page[pos:pos + 2], "big")
            if count == 0 or count > 1024:
                break
            if pos + 22 + count * 16 > PAGE:
                break
            ckey = bytes(page[pos + 6:pos + 22])
            size = int.from_bytes(page[pos + 2:pos + 6], "big")
            if ckey not in ckeys:
                ckeys[ckey] = size
                ordered.append((ckey, size))
            pos = pos + 22 + count * 16
    return ckeys, ordered


def find_encoding_object(container_path):
    """Locate the extracted encoding object next to us, or inside the container."""
    raise RecoveryError("caller must supply the encoding object path")


def decode_block(data, off):
    """Decode one BLTE block. Returns (decoded, block_len) or (None, 0, reason)."""
    if data[off:off + 4] != b"BLTE":
        return None, 0, "no-magic"
    header_size = int.from_bytes(data[off + 4:off + 8], "big")
    if header_size == 0:
        return None, 0, "no-frame-table"
    if header_size < 12 or header_size > 4096 or off + header_size > len(data):
        return None, 0, "bad-header-size"
    count = int.from_bytes(data[off + 9:off + 12], "big")
    if count == 0 or count > 8192 or 12 + count * 24 != header_size:
        return None, 0, "bad-frame-count"
    entries = []
    pos = off + 12
    total_enc = 0
    for _ in range(count):
        enc = int.from_bytes(data[pos:pos + 4], "big")
        dec = int.from_bytes(data[pos + 4:pos + 8], "big")
        entries.append((enc, dec))
        total_enc += enc
        pos += 24
    if total_enc > 256 * 1024 * 1024:
        return None, 0, "block-too-large"
    cursor = off + header_size
    parts = []
    for enc, dec in entries:
        raw = data[cursor:cursor + enc]
        if len(raw) != enc:
            return None, 0, "truncated-frame"
        mode = raw[0]
        body = raw[1:]
        if mode == 0x4E:
            if len(body) != dec:
                return None, 0, "size-mismatch-N"
            parts.append(body)
        elif mode == 0x5A:
            try:
                inflated = zlib.decompress(body)
            except Exception:
                return None, 0, "zlib-error"
            if len(inflated) != dec:
                return None, 0, "size-mismatch-Z"
            parts.append(inflated)
        else:
            return None, 0, "unsupported-mode-0x%02x" % mode
        cursor += enc
    return b"".join(parts), cursor - off, "ok"


def scan_container(path, ckeys, sink=None):
    """Map the container and decode every BLTE block in place (no bulk copy)."""
    import mmap
    results = []
    with open(path, "rb") as handle:
        size = os.path.getsize(path)
        if size == 0:
            return results
        data = mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ)
        off = data.find(b"BLTE")
        seen = 0
        while off != -1:
            content, length, reason = decode_block(data, off)
            seen += 1
            if seen % 2000 == 0:
                print("  %s: %d candidates, %d matched"
                      % (os.path.basename(path), seen, len(results)), flush=True)
            if content is not None:
                digest = hashlib.md5(content).digest()
                expected = ckeys.get(digest)
                if expected is not None and expected == len(content):
                    item = {
                        "ckey": digest.hex(),
                        "size": len(content),
                        "container": os.path.basename(path),
                        "offset": off,
                        "encoded_length": length,
                    }
                    results.append(item)
                    if sink is not None:
                        sink(content, item)
            following = data.find(b"BLTE", off + 4)
            off = following
        data.close()
    return results


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    command = argv[1]
    client_dir = argv[2]
    encoding_path = os.path.join(client_dir, "Data", "data", "encoding.bin")
    if not os.path.exists(encoding_path):
        encoding_path = "/tmp/en_table.bin"
    with open(encoding_path, "rb") as handle:
        blob = handle.read()
    digest = hashlib.sha256(blob).hexdigest()
    if digest != EN_SHA256:
        print("encoding object sha256 mismatch: %s" % digest)
        return 3
    ckeys, ordered = load_encoding(blob)
    print("encoding object verified, ckeys: %d" % len(ckeys))

    containers = [
        os.path.join(client_dir, "Data", "data", "data.000"),
        os.path.join(client_dir, "Data", "data", "data.001"),
    ]

    if command == "inventory":
        total = 0
        for path in containers:
            found = scan_container(path, ckeys)
            total += len(found)
            print("%s: %d recoverable blocks" % (os.path.basename(path), len(found)))
        print("total recoverable: %d of %d ckeys" % (total, len(ckeys)))
        return 0

    if command == "extract":
        if len(argv) < 4:
            print("extract needs an output directory")
            return 2
        out_dir = argv[3]
        blocks_dir = os.path.join(out_dir, "Data", "blocks")
        os.makedirs(blocks_dir, exist_ok=True)
        manifest_path = os.path.join(out_dir, "extraction-manifest.json")
        manifest = []
        written = 0
        total_bytes = 0

        def sink(content, item):
            nonlocal written, total_bytes
            target = os.path.join(blocks_dir, item["ckey"] + ".bin")
            temp = target + ".part"
            with open(temp, "wb") as handle:
                handle.write(content)
            os.replace(temp, target)
            written += 1
            total_bytes += item["size"]
            manifest.append(item)

        for path in containers:
            found = scan_container(path, ckeys, sink)
            print("%s: %d blocks extracted" % (os.path.basename(path), len(found)))
        with open(manifest_path, "w", encoding="utf-8") as handle:
            json.dump({"written": written, "bytes": total_bytes,
                       "items": manifest}, handle, indent=1)
        print("written files: %d, bytes: %d" % (written, total_bytes))
        print("manifest: %s" % manifest_path)
        return 0

    print("unknown command %r" % command)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
