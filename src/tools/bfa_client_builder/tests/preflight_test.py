#!/usr/bin/env python3
"""Preflight tests for bfa_client_patcher.

Starts local mock services (auth TCP, login REST, CDN NGDP) and checks
that the patcher's mandatory preflight gates the output file.

    preflight_test.py <patcher> <input-exe>

The input must be a real BFA 8.3.7 build 35662 executable.
"""

import hashlib
import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import socketserver

BUILD_KEY = "01d99c975c422649fc50589978c9f90f"
ARCHIVE_KEY = "0105f03cb8b8faceda8ea099c2f2f476"
CDN_KEY = "245f00b65d6d6c7cc7c52bab5c9e600c"

VERSIONS = ("Region!STRING:0|BuildId!DEC:4|VersionsName!String:0|"
            "BuildConfig!HEX:16|CDNConfig!HEX:16|KeyRing!HEX:16\n"
            "us|35662|8.3.7.35662|%s|%s|\n" % (BUILD_KEY, CDN_KEY))
CDNS = ("Name!STRING:0|Path!STRING:0|Hosts!STRING:0|Servers!STRING:0|"
        "ConfigPath!STRING:0\n"
        "us|tpr/wow|127.0.0.1|127.0.0.1|tpr/configs\n")


def start_http(handler_class, port):
    server = http.server.ThreadingHTTPServer(
        ("127.0.0.1", port), handler_class)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server


RANGE_PATH = ["", 0]


def make_index():
    block_kb, key_bytes, size_bytes, offset_bytes, hash_bytes = 4, 16, 4, 4, 8
    stride = (block_kb << 10) + key_bytes + hash_bytes
    body = bytearray(stride)
    body[0:16] = bytes.fromhex(ARCHIVE_KEY)
    body[16:20] = (64).to_bytes(4, "big")
    body[20:24] = (0).to_bytes(4, "big")
    footer = bytearray(28)
    footer[8] = 1
    footer[9] = 1
    footer[10] = 0
    footer[11] = block_kb
    footer[12] = offset_bytes
    footer[13] = size_bytes
    footer[14] = key_bytes
    footer[15] = hash_bytes
    footer[16:20] = (1).to_bytes(4, "little")
    return bytes(body + footer)


def make_handler(cdn_map):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body = cdn_map.get(self.path)
            if body is None and RANGE_PATH[0] == self.path:
                total = RANGE_PATH[1]
                start, end = 0, 3
                payload = b"BLTE"
                self.send_response(206)
                self.send_header("Content-Range",
                                 "bytes %d-%d/%d" % (start, end, total))
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)
                return
            if body is None:
                self.send_response(404)
                self.end_headers()
                return
            payload = body if isinstance(body, bytes) else body.encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)

        def log_message(self, fmt, *args):
            return

    return Handler


def free_port():
    probe = socket.socket()
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()
    return port


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        digest.update(handle.read())
    return digest.hexdigest()


def main():
    if len(sys.argv) < 3:
        print("usage: preflight_test.py <patcher> <input-exe>")
        return 2

    patcher, exe = sys.argv[1], sys.argv[2]
    work = tempfile.mkdtemp(prefix="bfa-preflight-")
    failures = 0

    def check(condition, name):
        nonlocal failures
        if condition:
            print("[PASS] " + name)
        else:
            failures += 1
            print("[FAIL] " + name)

    auth_port = free_port()
    rest_port = free_port()
    cdn_port = free_port()

    auth_sock = socket.socket()
    auth_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    auth_sock.bind(("127.0.0.1", auth_port))
    auth_sock.listen(4)
    stop = threading.Event()

    def accept_loop():
        while not stop.is_set():
            try:
                conn, _ = auth_sock.accept()
                conn.close()
            except OSError:
                return

    threading.Thread(target=accept_loop, daemon=True).start()
    rest = start_http(make_handler({"/": "ok"}), rest_port)
    index_body = make_index()
    cdn_map = {
        "/versions/35662": VERSIONS,
        "/cdns/35662": CDNS,
        "/tpr/configs/data/%s/%s/%s" % (
            BUILD_KEY[0:2], BUILD_KEY[2:4], BUILD_KEY):
            "build-name = BFA-35662\nbuild-id = 35662\n",
        "/tpr/configs/cdn/%s/%s/%s" % (
            CDN_KEY[0:2], CDN_KEY[2:4], CDN_KEY):
            "archives = %s\n" % ARCHIVE_KEY,
        "/tpr/wow/data/%s.index" % ARCHIVE_KEY: index_body,
    }
    RANGE_PATH[0] = "/tpr/wow/data/%s/%s/%s" % (
        ARCHIVE_KEY[0:2], ARCHIVE_KEY[2:4], ARCHIVE_KEY)
    RANGE_PATH[1] = 1024
    cdn = start_http(make_handler(cdn_map), cdn_port)

    base = [patcher,
            "--in", exe,
            "--server", "127.0.0.1:%d" % cdn_port,
            "--auth-server", "127.0.0.1",
            "--auth-port", str(auth_port),
            "--rest-port", str(rest_port),
            "--timeout", "3"]

    # 1. missing --auth-server is a usage error
    out = os.path.join(work, "missing.exe")
    run = subprocess.run(
        [patcher, "--in", exe, "--out", out,
         "--server", "127.0.0.1:%d" % cdn_port],
        capture_output=True, text=True)
    check(run.returncode == 2 and not os.path.exists(out),
          "missing --auth-server is a usage error and writes nothing")

    # 2. successful preflight patches the executable
    out = os.path.join(work, "ok.exe")
    before = sha256(exe)
    run = subprocess.run(base + ["--out", out], capture_output=True, text=True)
    if run.returncode != 0:
        print(run.stdout[-1500:])
        print(run.stderr[-1500:])
    check(run.returncode == 0 and os.path.exists(out),
          "successful preflight produces the patched executable")
    check("[PASS] All mandatory checks passed" in run.stdout,
          "checklist reports an overall pass")
    check("[PASS] TCP %d reachable" % auth_port in run.stdout,
          "checklist reports the authentication TCP check")
    check("[PASS] GET /versions/35662" in run.stdout,
          "checklist reports the versions check")
    check("[PASS] Archive index structurally validated" in run.stdout,
          "checklist reports the archive index validation")
    check("[PASS] HTTP 206 and Content-Range validated" in run.stdout,
          "checklist reports the range validation")
    check(sha256(exe) == before, "input executable is unchanged")

    # 3. unreachable auth service blocks output
    out = os.path.join(work, "noauth.exe")
    run = subprocess.run(
        base + ["--out", out, "--auth-port", str(free_port())],
        capture_output=True, text=True)
    check(run.returncode == 1 and not os.path.exists(out),
          "unreachable authentication service leaves no output")
    check("PREFLIGHT FAILED" in run.stdout and
          "No output executable was created" in run.stdout,
          "failure report states that nothing was written")

    # 4. bad versions response blocks output
    cdn_map["/versions/35662"] = "not a versions file\n"
    out = os.path.join(work, "badcden.exe")
    run = subprocess.run(base + ["--out", out], capture_output=True, text=True)
    check(run.returncode == 1 and not os.path.exists(out),
          "versions without a buildconfig leaves no output")
    cdn_map["/versions/35662"] = VERSIONS

    # 5. missing metadata route blocks output
    del cdn_map["/tpr/configs/data/%s/%s/%s" % (
        BUILD_KEY[0:2], BUILD_KEY[2:4], BUILD_KEY)]
    out = os.path.join(work, "nometa.exe")
    run = subprocess.run(base + ["--out", out], capture_output=True, text=True)
    check(run.returncode == 1 and not os.path.exists(out),
          "unreachable metadata route leaves no output")

    # 6. index 404 blocks output
    saved = cdn_map.pop("/tpr/wow/data/%s.index" % ARCHIVE_KEY)
    out = os.path.join(work, "noindex.exe")
    run = subprocess.run(base + ["--out", out], capture_output=True, text=True)
    check(run.returncode == 1 and not os.path.exists(out),
          "missing archive index leaves no output")

    # 7. malformed index blocks output
    cdn_map["/tpr/wow/data/%s.index" % ARCHIVE_KEY] = b"short"
    out = os.path.join(work, "badindex.exe")
    run = subprocess.run(base + ["--out", out], capture_output=True, text=True)
    check(run.returncode == 1 and not os.path.exists(out),
          "malformed archive index leaves no output")
    cdn_map["/tpr/wow/data/%s.index" % ARCHIVE_KEY] = saved

    stop.set()
    auth_sock.close()
    rest.shutdown()
    cdn.shutdown()
    shutil.rmtree(work, ignore_errors=True)

    if failures:
        print("PREFLIGHT TESTS FAILED (%d)" % failures)
        return 1
    print("ALL PREFLIGHT TESTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
