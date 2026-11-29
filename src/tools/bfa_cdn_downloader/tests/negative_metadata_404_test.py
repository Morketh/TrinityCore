#!/usr/bin/env python3
"""Negative end-to-end test for required metadata 404 handling.

Builds a modern NGDP fixture (encoding table + CKey/EKey metadata pairs),
serves it locally, and runs the real bfa_cdn_downloader binary.

The root CKey intentionally has two EKey variants: the first is missing
(404) and the second is valid. This proves metadata variant fallback.
The install EKey is intentionally missing, proving a required metadata
404 returns exit code 1 and completion "failed", never exit code 0.
"""

import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from fixture_server import make_archive_index, make_blte, md5hex  # noqa: E402


def encoding_table(entries):
    """entries: list of (ckey_hex, [ekey_hex, ...], decoded_size)."""
    page_size = 1024
    page = bytearray(page_size)
    offset = 0
    first_ckey = None

    for ckey_hex, ekey_hexes, decoded_size in entries:
        if first_ckey is None:
            first_ckey = bytes.fromhex(ckey_hex)
        page[offset] = len(ekey_hexes)
        offset += 1
        for shift in (32, 24, 16, 8, 0):
            page[offset] = (decoded_size >> shift) & 0xFF
            offset += 1
        page[offset:offset + 16] = bytes.fromhex(ckey_hex)
        offset += 16
        for ekey_hex in ekey_hexes:
            page[offset:offset + 16] = bytes.fromhex(ekey_hex)
            offset += 16

    if first_ckey is None:
        raise ValueError("encoding table needs at least one entry")

    page_hash = hashlib.md5(bytes(page)).digest()

    ekey_page = bytes(page_size)
    ekey_page_hash = hashlib.md5(ekey_page).digest()
    first_ekey = bytes.fromhex(entries[0][1][0])

    header = bytearray()
    header += b"EN"
    header += bytes([1, 16, 16])
    header += struct.pack(">HH", 1, 1)
    header += struct.pack(">II", 1, 1)
    header += bytes([0])
    header += struct.pack(">I", 1)
    header += b"S"

    body = bytearray(header)
    body += bytes(first_ckey)
    body += page_hash
    body += page
    body += first_ekey
    body += ekey_page_hash
    body += ekey_page
    body += b"T"
    return bytes(body)


def write_file(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as handle:
        handle.write(data)


def generate(root_dir, port):
    # Root has two EKeys: the first is missing, the second is valid.
    root_payload = b"negative-root-payload"
    root_encoded = make_blte(root_payload)
    root_ckey = md5hex(root_payload)
    root_ekey_missing = "aa" * 16
    root_ekey_valid = md5hex(root_encoded)

    install_payload = b"negative-install-payload"
    install_encoded = make_blte(install_payload)
    install_ckey = md5hex(install_payload)
    install_ekey_missing = "bb" * 16

    download_payload = b"negative-download-payload"
    download_encoded = make_blte(download_payload)
    download_ckey = md5hex(download_payload)
    download_ekey = md5hex(download_encoded)

    size_payload = b"negative-size-payload"
    size_encoded = make_blte(size_payload)
    size_ckey = md5hex(size_payload)
    size_ekey = md5hex(size_encoded)

    table_decoded = encoding_table([
        (root_ckey, [root_ekey_missing, root_ekey_valid], len(root_payload)),
        (install_ckey, [install_ekey_missing], len(install_payload)),
        (download_ckey, [download_ekey], len(download_payload)),
        (size_ckey, [size_ekey], len(size_payload)),
    ])
    table_encoded = make_blte(table_decoded)
    encoding_ckey = md5hex(table_decoded)
    encoding_ekey = md5hex(table_encoded)

    build_config = (
        "# Build Configuration\r\n"
        f"root = {root_ckey}\r\n"
        f"encoding = {encoding_ckey} {encoding_ekey}\r\n"
        f"encoding-size = {len(table_decoded)} {len(table_encoded)}\r\n"
        f"install = {install_ckey} {install_ekey_missing}\r\n"
        f"install-size = {len(install_payload)} {len(install_encoded)}\r\n"
        f"download = {download_ckey} {download_ekey}\r\n"
        f"download-size = {len(download_payload)} {len(download_encoded)}\r\n"
        f"size = {size_ckey} {size_ekey}\r\n"
        f"size-size = {len(size_payload)} {len(size_encoded)}\r\n"
        "build-name = TEST-99998fixture\r\n"
        "build-uid = test\r\n"
        "build-product = Fixture\r\n"
    ).encode()
    build_config_hash = md5hex(build_config)

    file_index_data = make_archive_index([(bytes(range(16)), 8)], 0)
    file_index_hash = md5hex(file_index_data[-0x1C:])
    patch_index_data = make_archive_index([(bytes(range(16, 32)), 8)], 0)
    patch_index_hash = md5hex(patch_index_data[-0x1C:])

    cdn_config = (
        "# CDN Configuration\r\n"
        "archives = \r\n"
        "archives-index-size = \r\n"
        "patch-archives = \r\n"
        "patch-archives-index-size = \r\n"
        f"file-index = {file_index_hash}\r\n"
        f"file-index-size = {len(file_index_data)}\r\n"
        f"patch-file-index = {patch_index_hash}\r\n"
        f"patch-file-index-size = {len(patch_index_data)}\r\n"
    ).encode()
    cdn_config_hash = md5hex(cdn_config)

    versions = (
        "Region!STRING:0|BuildConfig!HEX:16|CDNConfig!HEX:16|"
        "KeyRing!HEX:16|BuildId!DEC:4|VersionsName!String:0|"
        "ProductConfig!HEX:16\r\n"
        f"us|{build_config_hash}|{cdn_config_hash}||99998|"
        "9.9.9.99998|" + "ab" * 16 + "\r\n"
    ).encode()

    cdns = (
        "Name!STRING:0|Path!STRING:0|Hosts!STRING:0|Servers!STRING:0|"
        "ConfigPath!STRING:0\r\n"
        f"us|tpr/test|127.0.0.1:{port} |127.0.0.1:{port} |tpr/configs/data\r\n"
        f"xx|tpr/test|127.0.0.1:{port} |127.0.0.1:{port} |tpr/configs/data\r\n"
    ).encode()

    write_file(os.path.join(root_dir, "versions.tsv"), versions)
    write_file(os.path.join(root_dir, "cdns.tsv"), cdns)
    write_file(os.path.join(root_dir, "config", build_config_hash), build_config)
    write_file(os.path.join(root_dir, "config", cdn_config_hash), cdn_config)
    write_file(os.path.join(root_dir, "data", root_ekey_valid), root_encoded)
    write_file(os.path.join(root_dir, "data", encoding_ekey), table_encoded)
    write_file(os.path.join(root_dir, "data", download_ekey), download_encoded)
    write_file(os.path.join(root_dir, "data", size_ekey), size_encoded)
    write_file(os.path.join(root_dir, "data", file_index_hash + ".index"),
               file_index_data)
    write_file(os.path.join(root_dir, "patch", patch_index_hash + ".index"),
               patch_index_data)

    exe_path = os.path.join(root_dir, "fake-99998.exe")
    image = bytearray(b"\x90" * 8192)
    versions_url = f"http://127.0.0.1:{port}/versions/99998".encode()
    cdns_url = f"http://127.0.0.1:{port}/cdns/99998".encode()
    image[256:256 + len(versions_url) + 1] = versions_url + b"\x00"
    image[512:512 + len(cdns_url) + 1] = cdns_url + b"\x00"
    write_file(exe_path, image)

    return {
        "root_ckey": root_ckey,
        "root_ekey_missing": root_ekey_missing,
        "root_ekey_valid": root_ekey_valid,
        "install_ckey": install_ckey,
        "install_ekey_missing": install_ekey_missing,
        "exe": exe_path,
    }


class Handler(BaseHTTPRequestHandler):
    root = ""

    def log_message(self, format, *args):
        pass

    def _send(self, path):
        try:
            with open(path, "rb") as handle:
                data = handle.read()
        except OSError:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path == "/versions/99998":
            self._send(os.path.join(self.root, "versions.tsv"))
            return
        if path == "/cdns/99998":
            self._send(os.path.join(self.root, "cdns.tsv"))
            return
        for prefix, subdir in (
            ("/tpr/test/config/", "config"),
            ("/tpr/test/data/", "data"),
            ("/tpr/test/patch/", "patch"),
        ):
            if path.startswith(prefix):
                name = path[len(prefix):].split("/")[-1]
                self._send(os.path.join(self.root, subdir, name))
                return
        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()


def main():
    if len(sys.argv) != 2:
        print("usage: negative_metadata_404_test.py <bfa_cdn_downloader>",
              file=sys.stderr)
        return 2

    binary = os.path.abspath(sys.argv[1])
    work = tempfile.mkdtemp(prefix="bfa-negative-404-")
    port = 18998
    fixture = generate(work, port)

    Handler.root = work
    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()

    try:
        output = os.path.join(work, "out")
        install_dir = os.path.join(work, "install")
        completed = subprocess.run(
            [binary, "--exe", fixture["exe"], "--output", output,
             "--install-dir", install_dir, "--timeout", "10"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            timeout=60, check=False)
        print(completed.stdout.decode("utf-8", "replace"))

        manifest_path = os.path.join(output, ".acquisition", "manifest.json")
        if not os.path.exists(manifest_path):
            print("FAIL: manifest not written", file=sys.stderr)
            return 1

        import json
        with open(manifest_path) as handle:
            manifest = json.load(handle)

        files = {entry["logical_name"]: entry
                 for entry in manifest.get("files", [])}
        root = files.get("root", {})
        install_entry = files.get("install", {})

        install_manifest_path = os.path.join(
            output, ".acquisition", "install-manifest.json")
        install_manifest = {}

        if os.path.exists(install_manifest_path):
            with open(install_manifest_path) as handle:
                install_manifest = json.load(handle)

        checks = [
            ("failed installation manifest is written",
             os.path.exists(install_manifest_path)),
            ("failed installation state is failed",
             install_manifest.get("state") == "failed"),
            ("failed installation did not claim data payloads",
             install_manifest.get("data_archives_complete") is False),
            ("process exit code is 1", completed.returncode == 1),
            ("manifest exit_code is 1", manifest.get("exit_code") == 1),
            ("manifest completion is failed",
             manifest.get("completion") == "failed"),
            ("root variant fallback succeeded",
             root.get("status") == "downloaded" and
             root.get("ekey") == fixture["root_ekey_valid"]),
            ("root attempted the unavailable variant first",
             any(a.get("http_status") == 404 and
                 fixture["root_ekey_missing"] in a.get("url", "")
                 for a in root.get("attempts", []))),
            ("install is required and failed",
             install_entry.get("required") is True and
             install_entry.get("status") == "failed"),
            ("install retained its HTTP 404 attempt",
             any(a.get("http_status") == 404 and
                 fixture["install_ekey_missing"] in a.get("url", "")
                 for a in install_entry.get("attempts", []))),
        ]

        failed = 0
        for name, ok in checks:
            print(("[PASS] " if ok else "[FAIL] ") + name)
            if not ok:
                failed += 1

        if failed:
            print(f"FAILED: {failed} negative metadata checks", file=sys.stderr)
            return 1

        print("ALL NEGATIVE METADATA 404 CHECKS PASSED")
        return 0
    finally:
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    sys.exit(main())
