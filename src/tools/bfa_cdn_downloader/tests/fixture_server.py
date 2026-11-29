#!/usr/bin/env python3
"""Controlled fixture CDN server for bfa_cdn_downloader integration tests.

Generates a complete synthetic NGDP/TACT tree at startup:
  versions/cdns TSV endpoints, MD5-named build+CDN configs,
  BLTE-framed metadata files (root/encoding/install/download/size),
  one healthy archive with a structurally valid .index,
  one archive whose data/index responses are fake-empty HTTP 200
  (hash prefix 'ee'), and one whose responses are truncated
  mid-body (hash prefix 'dd').

Usage: fixture_server.py <port> <fixture-dir>
Writes <fixture-dir>/generation_info.txt (key=value) describing every
generated hash, size, and digest for the C++ integration test.
"""

import hashlib
import os
import struct
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def md5hex(data: bytes) -> str:
    return hashlib.md5(data).hexdigest()


def make_blte(payload: bytes) -> bytes:
    """Single-frame uncompressed BLTE ('N' mode)."""
    mode = b"N"
    raw = mode + payload
    raw_size = len(raw)
    logical_size = len(payload)
    block_hash = hashlib.md5(raw).digest()
    num_blocks = 1
    header_size = 12 + 24 * num_blocks
    header = b"BLTE" + struct.pack(">I", header_size)
    chunk_info = bytes([0xF]) + num_blocks.to_bytes(3, "big")
    chunk_info += struct.pack(">II", raw_size, logical_size)
    chunk_info += block_hash
    return header + chunk_info + raw


def make_archive_index(entries, offset_bytes=4):
    """entries: list of (key16, size[, offset]). 4KB block layout.

    offset_bytes=0 builds a loose file-index (no archive offsets),
    matching the production loose-index format.
    """
    key_bytes = 16
    size_bytes = 4
    entry_size = key_bytes + size_bytes + offset_bytes
    block_size = 4096
    entries_per_block = block_size // entry_size
    num_blocks = (len(entries) + entries_per_block - 1) // entries_per_block

    blocks = bytearray()
    last_keys = []
    block_hashes = bytearray()
    idx = 0
    for _b in range(num_blocks):
        block = bytearray()
        last_key = None
        count = 0
        while idx < len(entries) and count < entries_per_block:
            entry = entries[idx]
            key, size = entry[0], entry[1]
            block += key
            block += size.to_bytes(size_bytes, "big")
            if offset_bytes > 0:
                block += entry[2].to_bytes(offset_bytes, "big")
            last_key = key
            idx += 1
            count += 1
        if last_key is None:
            last_key = b"\x00" * key_bytes
        block += b"\x00" * (block_size - len(block))
        blocks += block
        last_keys.append(last_key)
        block_hashes += hashlib.md5(bytes(block)).digest()[:8]

    toc = bytearray()
    for key in last_keys:
        toc += key
    toc += block_hashes

    footer_body = bytearray()
    footer_body += bytes([1])   # formatRevision
    footer_body += bytes([0])   # flags0
    footer_body += bytes([0])   # flags1
    footer_body += bytes([block_size >> 10])
    footer_body += bytes([offset_bytes])
    footer_body += bytes([size_bytes])
    footer_body += bytes([key_bytes])
    footer_body += bytes([8])   # hashBytes
    footer_body += struct.pack("<I", len(entries))
    footer_hash = hashlib.md5(bytes(footer_body) + b"\x00" * 8).digest()[:8]

    toc_hash = hashlib.md5(bytes(toc) + bytes(block_hashes)).digest()[:8]
    footer = toc_hash + footer_body + footer_hash
    data = bytes(blocks) + bytes(toc) + bytes(footer)
    return data


def generate_tree(fixdir: str, port: int):
    os.makedirs(fixdir, exist_ok=True)
    info = {}

    # Metadata payloads (distinct, deterministic content).
    root_payload = b"fixture-root-payload-" + b"R" * 37
    encoding_payload = b"fixture-encoding-payload-" + b"E" * 75
    install_payload = b"fixture-install-payload-" + b"I" * 25
    download_payload = b"fixture-download-payload-" + b"D" * 23

    root_file = make_blte(root_payload)
    encoding_file = make_blte(encoding_payload)
    install_file = make_blte(install_payload)
    download_file = make_blte(download_payload)

    root_hash = md5hex(root_file)
    encoding_hash = md5hex(encoding_file)
    install_hash = md5hex(install_file)
    download_hash = md5hex(download_file)

    # Purged metadata object: referenced by the build config but
    # deliberately never stored, so every fetch attempt 404s. The
    # downloader must record this as a purge warning, not a failure.
    purged_metadata_hash = "6e" * 16
    purged_metadata_size = 7000

    # Healthy archive: two BLTE fragments.
    frag1 = make_blte(b"fragment-one-" + b"A" * 51)
    frag2 = make_blte(b"fragment-two-" + b"B" * 37)
    archive = frag1 + frag2
    key1 = hashlib.md5(frag1).digest()
    key2 = hashlib.md5(frag2).digest()
    index_data = make_archive_index([
        (key1, len(frag1), 0),
        (key2, len(frag2), len(frag1)),
    ])
    archive_name = md5hex(index_data[-0x1C:])

    # Healthy patch archive: two BLTE fragments.
    pfrag = make_blte(b"patch-fragment-" + b"P" * 33)
    pfrag2 = make_blte(b"patch-fragment-two-" + b"Q" * 29)
    patch_archive = pfrag + pfrag2
    pkey = hashlib.md5(pfrag).digest()
    pkey2 = hashlib.md5(pfrag2).digest()
    patch_index_data = make_archive_index([
        (pkey, len(pfrag), 0),
        (pkey2, len(pfrag2), len(pfrag)),
    ])
    patch_archive_name = md5hex(patch_index_data[-0x1C:])

    # Loose file-index (offset_bytes=0), stored under its naming
    # chain hash MD5(footer).
    file_index_data = make_archive_index(
        [(key1, len(frag1)), (key2, len(frag2))], offset_bytes=0)
    file_index_hash = md5hex(file_index_data[-0x1C:])

    # Purged objects: referenced but never stored.
    purged_archive_name = "4f" + "2" * 30
    purged_file_index_hash = "5a" * 16

    # Failure-mode archives: names chosen by prefix; the server
    # never returns valid content for these.
    empty_archive_name = "ee" + "0" * 30
    trunc_archive_name = "dd" + "1" * 30

    build_config = (
        "# Build Configuration\r\n"
        f"root = {root_hash}\r\n"
        f"encoding = {encoding_hash}\r\n"
        f"encoding-size = {len(encoding_file)}\r\n"
        f"install = {install_hash}\r\n"
        f"install-size = {len(install_file)}\r\n"
        f"download = {download_hash}\r\n"
        f"download-size = {len(download_file)}\r\n"
        f"size = {purged_metadata_hash}\r\n"
        f"size-size = {purged_metadata_size}\r\n"
        "build-name = TEST-99999fixture\r\n"
        "build-uid = test\r\n"
        "build-product = Fixture\r\n"
    ).encode()
    build_config_hash = md5hex(build_config)

    cdn_config = (
        "# CDN Configuration\r\n"
        f"archives = {archive_name} {empty_archive_name} "
        f"{trunc_archive_name} {purged_archive_name}\r\n"
        f"archives-index-size = {len(index_data)} {len(index_data)} "
        f"{len(index_data)} {len(index_data)}\r\n"
        f"patch-archives = {patch_archive_name}\r\n"
        f"patch-archives-index-size = {len(patch_index_data)}\r\n"
        f"file-index = {file_index_hash}\r\n"
        f"file-index-size = {len(file_index_data)}\r\n"
        f"patch-file-index = {purged_file_index_hash}\r\n"
        f"patch-file-index-size = 4242\r\n"
    ).encode()
    cdn_config_hash = md5hex(cdn_config)

    versions = (
        "Region!STRING:0|BuildConfig!HEX:16|CDNConfig!HEX:16|"
        "KeyRing!HEX:16|BuildId!DEC:4|VersionsName!String:0|"
        "ProductConfig!HEX:16\r\n"
        f"us|{build_config_hash}|{cdn_config_hash}||99999|"
        "9.9.9.99999|" + "ab" * 16 + "\r\n"
        f"eu|{build_config_hash}|{cdn_config_hash}||99999|"
        "9.9.9.99999|" + "ab" * 16 + "\r\n"
    ).encode()

    cdns = (
        "Name!STRING:0|Path!STRING:0|Hosts!STRING:0|Servers!STRING:0|"
        "ConfigPath!STRING:0\r\n"
        f"us|tpr/test|127.0.0.1:{port} |127.0.0.1:{port} |tpr/configs/data\r\n"
        f"xx|tpr/test|127.0.0.1:{port} |127.0.0.1:{port} |tpr/configs/data\r\n"
    ).encode()

    def store(rel, data):
        path = os.path.join(fixdir, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as handle:
            handle.write(data)

    store("versions.tsv", versions)
    store("cdns.tsv", cdns)
    store(f"config/{build_config_hash}", build_config)
    store(f"config/{cdn_config_hash}", cdn_config)
    store(f"config/{root_hash}", root_file)
    store(f"config/{encoding_hash}", encoding_file)
    store(f"config/{install_hash}", install_file)
    store(f"config/{download_hash}", download_file)
    store(f"data/{archive_name}", archive)
    store(f"data/{archive_name}.index", index_data)
    store(f"data/{trunc_archive_name}", archive)
    store(f"data/{trunc_archive_name}.index", index_data)
    # The ee* objects must EXIST so the handler's fake-empty-200 mode
    # applies (a missing file would 404 and test the purge path
    # instead). The server answers 200 with a zero-length body.
    store(f"data/{empty_archive_name}", archive)
    store(f"data/{empty_archive_name}.index", index_data)
    store(f"data/{patch_archive_name}", patch_archive)
    store(f"data/{patch_archive_name}.index", patch_index_data)
    store(f"data/{file_index_hash}", file_index_data)

    info.update({
        "port": str(port),
        "build_config_hash": build_config_hash,
        "cdn_config_hash": cdn_config_hash,
        "root_hash": root_hash,
        "encoding_hash": encoding_hash,
        "encoding_size": str(len(encoding_file)),
        "install_hash": install_hash,
        "download_hash": download_hash,
        "purged_metadata_hash": purged_metadata_hash,
        "archive_name": archive_name,
        "archive_size": str(len(archive)),
        "archive_index_size": str(len(index_data)),
        "empty_archive_name": empty_archive_name,
        "trunc_archive_name": trunc_archive_name,
        "purged_archive_name": purged_archive_name,
        "patch_archive_name": patch_archive_name,
        "patch_archive_size": str(len(patch_archive)),
        "patch_archive_index_size": str(len(patch_index_data)),
        "file_index_hash": file_index_hash,
        "file_index_size": str(len(file_index_data)),
        "purged_file_index_hash": purged_file_index_hash,
    })

    with open(os.path.join(fixdir, "generation_info.txt"), "w") as out:
        for key in sorted(info):
            out.write(f"{key}={info[key]}\n")

    return info


class FixtureHandler(BaseHTTPRequestHandler):
    fixdir = "."

    def log_message(self, format, *args):
        pass

    def _send_file(self, path, mode="full"):
        try:
            with open(path, "rb") as handle:
                data = handle.read()
        except OSError:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        range_start = None
        range_end = None
        range_header = self.headers.get("Range")
        if range_header and range_header.startswith("bytes="):
            spec = range_header[len("bytes="):]
            if "-" in spec:
                left, right = spec.split("-", 1)
                try:
                    range_start = int(left)
                    range_end = int(right) if right else len(data) - 1
                except ValueError:
                    range_start = None
                    range_end = None

        if mode == "empty":
            # Fake success: HTTP 200 with an empty body, mimicking a
            # decommissioned CDN front end.
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return

        if range_start is not None:
            if (range_start < 0 or range_start >= len(data) or
                    range_end < range_start):
                self.send_response(416)
                self.send_header("Content-Range",
                                 "bytes */" + str(len(data)))
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            payload = data[range_start:min(range_end + 1, len(data))]
            status = 206
        else:
            payload = data
            status = 200

        if mode == "truncate":
            # Simulated interruption: promise the full length, send
            # half, then slam the connection shut.
            self.send_response(status)
            self.send_header("Content-Type", "application/octet-stream")
            if status == 206:
                self.send_header(
                    "Content-Range",
                    "bytes %d-%d/%d" %
                    (range_start, range_start + len(payload) - 1, len(data)))
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            try:
                self.wfile.write(payload[: len(payload) // 2])
                self.wfile.flush()
                self.connection.close()
            except OSError:
                pass
            return

        self.send_response(status)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Accept-Ranges", "bytes")
        if status == 206:
            self.send_header(
                "Content-Range",
                "bytes %d-%d/%d" %
                (range_start, range_start + len(payload) - 1, len(data)))
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        path = self.path.split("?")[0]

        if path == "/versions/99999":
            self._send_file(os.path.join(self.fixdir, "versions.tsv"))
            return

        if path == "/cdns/99999":
            self._send_file(os.path.join(self.fixdir, "cdns.tsv"))
            return

        for prefix, subdir in (
            ("/tpr/test/config/", "config"),
            ("/tpr/test/data/", "data"),
            ("/tpr/test/patch/", "patch"),
        ):
            if path.startswith(prefix):
                rest = path[len(prefix):]
                name = rest.split("/")[-1]
                mode = "full"
                if name.startswith("ee"):
                    mode = "empty"
                elif name.startswith("dd"):
                    mode = "truncate"
                self._send_file(
                    os.path.join(self.fixdir, subdir, name), mode)
                return

        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()


def main():
    port = int(sys.argv[1])
    fixdir = sys.argv[2]
    generate_tree(fixdir, port)
    FixtureHandler.fixdir = fixdir
    server = ThreadingHTTPServer(("127.0.0.1", port), FixtureHandler)
    ready = os.path.join(fixdir, "server.ready")
    with open(ready, "w") as handle:
        handle.write("ready\n")
    server.serve_forever()


if __name__ == "__main__":
    main()
