#!/usr/bin/env python3
"""Deterministic retry tests for archive fragment acquisition.

Uses the existing fixture tree generator, then prepends one special
archive whose payload returns HTTP 503 once before succeeding, or always
returns HTTP 503. No live CDN is contacted.
"""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import ThreadingHTTPServer

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from fixture_server import (  # noqa: E402
    FixtureHandler, generate_tree, make_archive_index, make_blte, md5hex)


def add_archive(fixdir, payload, name_prefix, mode):
    fragment = make_blte(payload)
    index = make_archive_index(
        [(hashlib.md5(fragment).digest(), len(fragment), 0)])
    archive_name = md5hex(index[-0x1C:])

    data_dir = os.path.join(fixdir, "data")
    os.makedirs(data_dir, exist_ok=True)
    with open(os.path.join(data_dir, archive_name), "wb") as handle:
        handle.write(fragment)
    with open(os.path.join(data_dir, archive_name + ".index"), "wb") as handle:
        handle.write(index)

    with open(os.path.join(fixdir, "generation_info.txt")) as handle:
        info = dict(line.strip().split("=", 1)
                    for line in handle if "=" in line)

    cdn_path = os.path.join(fixdir, "config", info["cdn_config_hash"])
    with open(cdn_path, "rb") as handle:
        cdn = handle.read().decode()
    lines = cdn.split("\r\n")
    for i, line in enumerate(lines):
        if line.startswith("archives = "):
            lines[i] = ("archives = " + archive_name + " " +
                        line[len("archives = "):])
        elif line.startswith("archives-index-size = "):
            lines[i] = ("archives-index-size = " + str(len(index)) + " " +
                        line[len("archives-index-size = "):])
    cdn_bytes = "\r\n".join(lines).encode()

    new_cdn_hash = md5hex(cdn_bytes)
    with open(os.path.join(fixdir, "config", new_cdn_hash), "wb") as handle:
        handle.write(cdn_bytes)

    versions_path = os.path.join(fixdir, "versions.tsv")
    with open(versions_path, "rb") as handle:
        versions = handle.read()
    versions = versions.replace(
        info["cdn_config_hash"].encode(), new_cdn_hash.encode())
    with open(versions_path, "wb") as handle:
        handle.write(versions)

    return archive_name, mode


class RetryHandler(FixtureHandler):
    special_name = ""
    special_mode = "full"
    counts = {}

    def _send_file(self, path, mode="full"):
        if (os.path.basename(path) == self.special_name and
                not path.endswith(".index")):
            key = self.path.split("?")[0]
            seen = self.counts.get(key, 0)
            self.counts[key] = seen + 1
            if self.special_mode == "exhausted" or seen == 0:
                self.send_response(503)
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
        return super()._send_file(path, mode)


def run_case(binary, mode, port):
    work = tempfile.mkdtemp(prefix="bfa-retry-")
    generate_tree(work, port)
    archive_name, _ = add_archive(
        work, b"retry-payload-" + (b"R" * 41), "retry", mode)

    RetryHandler.fixdir = work
    RetryHandler.special_name = archive_name
    RetryHandler.special_mode = mode
    RetryHandler.counts = {}
    server = ThreadingHTTPServer(("127.0.0.1", port), RetryHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()

    try:
        exe = os.path.join(work, "fake-retry.exe")
        image = bytearray(b"\x90" * 8192)
        versions = ("http://127.0.0.1:%d/versions/99999" % port).encode()
        cdns = ("http://127.0.0.1:%d/cdns/99999" % port).encode()
        image[256:256 + len(versions) + 1] = versions + b"\x00"
        image[512:512 + len(cdns) + 1] = cdns + b"\x00"
        with open(exe, "wb") as handle:
            handle.write(image)

        output = os.path.join(work, "out")
        completed = subprocess.run(
            [binary, "--exe", exe, "--output", output,
             "--with-archives=1", "--max-archive-fragments=1",
             "--timeout", "10"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            timeout=60, check=False)

        manifest_path = os.path.join(output, ".acquisition", "manifest.json")
        with open(manifest_path) as handle:
            manifest = json.load(handle)
        entry = None
        for item in manifest.get("files", []):
            if item.get("logical_name") == "archive-" + archive_name:
                entry = item
                break

        attempts = []
        if entry is not None:
            attempts = [(a.get("http_status"), a.get("verification_result"),
                         a.get("content_range"), a.get("bytes_received"),
                         a.get("bytes_requested"))
                        for a in entry.get("attempts", [])]

        final_path = os.path.join(
            output, ".acquisition", "cdn", "data", archive_name[:2], archive_name[2:4],
            archive_name)

        if mode == "transient":
            ok = (completed.returncode == 0 and
                  manifest.get("exit_code") == 0 and
                  entry is not None and
                  entry.get("status") == "downloaded" and
                  len(attempts) >= 2 and
                  attempts[0][0] == 503 and
                  attempts[1][0] == 206 and
                  attempts[1][2] != "" and
                  attempts[1][3] == attempts[1][4] and
                  os.path.exists(final_path))
            label = "transient 503 then 206 retry succeeds"
        else:
            ok = (completed.returncode == 1 and
                  manifest.get("exit_code") == 1 and
                  manifest.get("completion") == "failed" and
                  entry is not None and
                  entry.get("status") == "failed" and
                  len(attempts) == 2 and
                  all(a[0] == 503 for a in attempts) and
                  not os.path.exists(final_path))
            label = "retry exhaustion fails and preserves every attempt"

        print(("[PASS] " if ok else "[FAIL] ") + label)
        if attempts:
            print("  attempts:", attempts)
        if not ok:
            print(completed.stdout.decode("utf-8", "replace"))
            print("  manifest exit:", manifest.get("exit_code"),
                  "completion:", manifest.get("completion"))
        return 0 if ok else 1
    finally:
        server.shutdown()
        server.server_close()
        shutil.rmtree(work, ignore_errors=True)


def main():
    if len(sys.argv) != 2:
        print("usage: archive_retry_test.py <bfa_cdn_downloader>",
              file=sys.stderr)
        return 2
    binary = os.path.abspath(sys.argv[1])
    failed = 0
    failed += run_case(binary, "transient", 18997)
    failed += run_case(binary, "exhausted", 18996)
    if failed:
        print("ARCHIVE RETRY TESTS FAILED", file=sys.stderr)
        return 1
    print("ALL ARCHIVE RETRY TESTS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
