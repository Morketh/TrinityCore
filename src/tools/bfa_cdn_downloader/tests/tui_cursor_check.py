#!/usr/bin/env python3
"""Verify that an interrupted TUI run restores the terminal cursor.

Runs the downloader on a pseudo-terminal, waits for the TUI to hide the
cursor, sends SIGINT, and checks that a show-cursor sequence is written
before the process dies.

    tui_cursor_check.py <bfa_cdn_downloader> <exe-that-points-at-a-blackhole>
"""

import os
import pty
import select
import signal
import subprocess
import sys
import tempfile
import time

HIDE = b"\x1b[?25l"
SHOW = b"\x1b[?25h"


def run(binary, exe, interrupt, timeout=45, extra=None):
    master, slave = pty.openpty()
    out_dir = tempfile.mkdtemp(prefix="bfa-tui-cursor-")
    process = subprocess.Popen(
        [binary, "--exe", exe, "--output", out_dir,
         "--tui"] + (extra or ["--timeout", "240"]),
        stdin=subprocess.DEVNULL, stdout=slave, stderr=slave,
        close_fds=True)
    os.close(slave)

    output = bytearray()
    saw_hide = False
    deadline = time.time() + timeout
    signalled = False

    while time.time() < deadline:
        ready, _, _ = select.select([master], [], [], 0.2)

        if ready:
            try:
                chunk = os.read(master, 65536)
            except OSError:
                break

            if not chunk:
                break

            output.extend(chunk)

            if HIDE in output:
                saw_hide = True

                if interrupt and not signalled:
                    process.send_signal(signal.SIGINT)
                    signalled = True

        if process.poll() is not None and not ready:
            break

    if process.poll() is None:
        process.kill()

    process.wait()

    try:
        while True:
            ready, _, _ = select.select([master], [], [], 0.2)

            if not ready:
                break

            chunk = os.read(master, 65536)

            if not chunk:
                break

            output.extend(chunk)
    except OSError:
        pass

    os.close(master)
    return bytes(output), process.returncode, saw_hide


def main():
    if len(sys.argv) < 3:
        print("usage: tui_cursor_check.py <downloader> <exe>")
        return 2

    binary, exe = sys.argv[1], sys.argv[2]
    failures = 0

    output, code, saw_hide = run(binary, exe, interrupt=True)

    if saw_hide:
        print("[PASS] TUI hides the cursor while running")
    else:
        failures += 1
        print("[FAIL] TUI never hid the cursor (no TUI capture)")

    hide_at = output.find(HIDE)
    show_at = output.rfind(SHOW)

    if show_at != -1 and show_at > hide_at:
        print("[PASS] SIGINT restores the cursor before exit")
    else:
        failures += 1
        print("[FAIL] no show-cursor sequence after SIGINT")

    if code != 0:
        print("[PASS] process terminated by SIGINT (rc=%d)" % code)
    else:
        failures += 1
        print("[FAIL] process exited 0, the signal path was not exercised")

    if SHOW in output[output.rfind(HIDE) + len(HIDE):]:
        print("[PASS] restore written after the last hide")
    else:
        failures += 1
        print("[FAIL] restore not written after the last hide")

    # Normal failure path: the run ends on its own and must still restore.
    output, code, saw_hide = run(
        binary, exe, interrupt=False, timeout=45, extra=["--timeout", "1"])

    if saw_hide and SHOW in output:
        print("[PASS] normal exit restores the cursor")
    else:
        failures += 1
        print("[FAIL] normal exit left the cursor hidden")

    if failures:
        print("TUI CURSOR TESTS FAILED (%d)" % failures)
        print("tail:", output[-400:])
        return 1

    print("ALL TUI CURSOR TESTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
