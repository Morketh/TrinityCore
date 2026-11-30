#!/usr/bin/env python3
"""Deterministic NGDP fixture server for the downloader tests.

Modes:
  partial  - configs and archives exist; root/encoding/install/download/size
             are absent, which is what the Firestorm mirror looks like today.
  complete - every required object exists.
  invalid  - the build config is malformed (root is not a 32-char hash).

Also serves /redirect/object (two 302 hops) and /loop/a <-> /loop/b for the
redirect tests, and honours Range requests so the probe's presence checks and
the Range-preservation assertions exercise real 206 responses.
"""

import argparse
import hashlib
import http.server
import json
import socketserver
import struct
import sys
import zlib

BUILD_HASH = "84de191d3233a2b0a75b5bad9de8e0ea"
CDN_HASH = "6f80a0de99008a493e84d5242e55c1b8"
ARCHIVE = "0017a402f556fbece46c38dc431a2c9b"
ARCHIVE_INDEX = "003b147730a109e3a480d32a54280955"
GROUP = "347b6a33dec2b1a4c049816fa9fb962e"
ROOT = "bfbf24895e7f89dc84aec5de7507ed92"
ENCODING = "d4fd5d1a004460980c186760da8ef237"
INSTALL = "a854ca6196d5890e7c4c2f5149da1589"
DOWNLOAD = "aefa6f3c7123796ef0d375869cb2d5bc"
SIZE = "b3e00e4a30e586e1bc78957fe54ad7df"

VERSIONS = (
    "Region!STRING:0|BuildConfig!HEX:16|CDNConfig!HEX:16|KeyRing!HEX:16"
    "|BuildId!DEC:4|VersionsName!String:0|ProductConfig!HEX:16\n"
    "## seqn = 1\n"
    "us|%s|%s|3ca57fe7319a297346440e4d2a03a0cd|63704|11.2.5.63704"
    "|53020d32e1a25648c8e1eafd5771935f\n" % (BUILD_HASH, CDN_HASH)
)

CDNS = (
    "Name!STRING:0|Path!STRING:0|Hosts!STRING:0|Servers!STRING:0"
    "|ConfigPath!STRING:0\n"
    "## seqn = 1\n"
    "us|tpr/wow|127.0.0.1| |tpr/configs/data\n"
)

CDN_CONFIG = (
    "# CDN Configuration\n"
    "archives = %s\n"
    "archives-index-size = 173068\n"
    "archive-group = %s\n"
    "file-index = ca57c204346dbfa6ca36e5fba5ec277c\n"
    "file-index-size = 486188\n" % (ARCHIVE, GROUP)
)


def make_blte(payload: bytes, compress: bool = True) -> bytes:
    """Deterministic single-frame BLTE object, laid out like the client's."""
    body = payload
    mode = b"N"
    if compress:
        body = zlib.compress(payload)
        mode = b"Z"
    frame = mode + body
    header_size = 12 + 24
    frame_table = (
        struct.pack(">I", len(frame))
        + struct.pack(">I", len(payload))
        + hashlib.md5(frame).digest()
    )
    return (
        b"BLTE"
        + struct.pack(">I", header_size)
        + b"\x0f"
        + struct.pack(">I", 1)[1:]
        + frame_table
        + frame
    )


BLTE_BLOB = make_blte(b"tww-fixture-payload-" * 8)
FLAKY_COUNTER = {"n": 0}


def build_config(mode):
    root = ROOT if mode != "invalid" else "not-a-hash"
    return (
        "# Build Configuration\n"
        "root = %s\n"
        "install = %s\n"
        "install-size = 18047\n"
        "download = %s\n"
        "download-size = 64656054\n"
        "size = %s\n"
        "size-size = 43319337\n"
        "encoding = %s\n"
        "encoding-size = 176147452\n"
        "patch = f0b77fb9353dddccf4745fa9189b1394\n"
        "patch-size = 1871417\n"
        "patch-config = 03846c3b64b7ef512148d226b02f0f7e\n"
        "patch-index = 1a819a32aabce9b34b3bde4ed19a9c39\n"
        "patch-index-size = 3510009\n"
        "build-name = WOW-63704patch11.2.5_Retail\n"
        "build-uid = wow\n"
        "build-product = WoW\n"
        "vfs-root = c8512fae4ef5c980d8d0c263c5987bdb\n"
        "vfs-root-size = 4096\n"
        "vfs-1 = aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
        "vfs-1-size = 1024\n"
        % (root, INSTALL, DOWNLOAD, SIZE, ENCODING)
    )


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    mode = "partial"

    def log_message(self, format, *args):
        pass

    def _send(self, status, body, extra=None):
        self.send_response(status)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        if extra:
            for name, value in extra.items():
                self.send_header(name, value)
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _maybe_range(self, body):
        header = self.headers.get("Range")
        if not header or not header.startswith("bytes="):
            self._send(200, body)
            return
        spec = header[len("bytes="):]
        first, _, last = spec.partition("-")
        start = int(first) if first else 0
        end = int(last) if last else len(body) - 1
        end = min(end, len(body) - 1)
        chunk = body[start:end + 1]
        self._send(206, chunk, {
            "Content-Range": "bytes %d-%d/%d" % (start, end, len(body))
        })

    def do_GET(self):
        path = self.path.split("?")[0]

        if path == "/versions":
            self._send(200, VERSIONS.encode())
            return
        if path == "/cdns":
            self._send(200, CDNS.encode())
            return
        if path == "/redirect/object":
            self._send(302, b"", {"Location": "/redirect/object2"})
            return
        if path == "/redirect/object2":
            self._send(
                302, b"",
                {"Location": "/tpr/wow/data/%s/%s/%s"
                    % (ARCHIVE[0:2], ARCHIVE[2:4], ARCHIVE)})
            return
        if path == "/loop/a":
            self._send(302, b"", {"Location": "/loop/b"})
            return
        if path == "/loop/b":
            self._send(302, b"", {"Location": "/loop/a"})
            return

        if path == "/tpr/wow/config/%s/%s/%s" % (
                BUILD_HASH[0:2], BUILD_HASH[2:4], BUILD_HASH):
            self._send(200, build_config(self.mode).encode())
            return
        if path == "/tpr/wow/config/%s/%s/%s" % (
                CDN_HASH[0:2], CDN_HASH[2:4], CDN_HASH):
            self._send(200, CDN_CONFIG.encode())
            return

        if path.endswith(ARCHIVE + ".index") or path.endswith(
                ARCHIVE_INDEX + ".index"):
            self._maybe_range(b"INDEX-BYTES" * 16)
            return
        if path.endswith(GROUP + ".index"):
            self._maybe_range(b"GROUP-BYTES" * 16)
            return
        if path.endswith(ARCHIVE):
            self._maybe_range(BLTE_BLOB)
            return
        if path == "/flaky/object":
            FLAKY_COUNTER["n"] += 1
            if FLAKY_COUNTER["n"] <= 2:
                self._send(500, b"boom")
            else:
                self._maybe_range(BLTE_BLOB)
            return
        if path == "/two-block/object":
            self._maybe_range(BLTE_BLOB + BLTE_BLOB)
            return
        if path == "/always500/object":
            self._send(500, b"boom")
            return
        if path == "/short/object":
            self._maybe_range(BLTE_BLOB[: len(BLTE_BLOB) - 8])
            return
        if path == "/garbage/object":
            self._maybe_range(b"not-a-blte-object" * 8)
            return

        if self.mode == "complete":
            for known in (ROOT, ENCODING, INSTALL, DOWNLOAD, SIZE):
                if path.endswith(known):
                    self._maybe_range(b"MANIFEST" * 16)
                    return

        self._send(404, b"not found")

    def do_HEAD(self):
        self.do_GET()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=0)
    parser.add_argument(
        "--mode", choices=["partial", "complete", "invalid"],
        default="partial")
    parser.add_argument("--report-port", default="")
    args = parser.parse_args()

    Handler.mode = args.mode

    with socketserver.TCPServer(("127.0.0.1", args.port), Handler) as server:
        server.allow_reuse_address = True
        port = server.server_address[1]
        if args.report_port:
            with open(args.report_port, "w") as handle:
                handle.write(str(port))
        sys.stderr.write("fixture server on %d mode=%s\n" % (port, args.mode))
        sys.stderr.flush()
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
