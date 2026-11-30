#!/bin/bash
# Drives the offline suite plus the HTTP suite against tests/fixture_server.py.
#
# Usage: tests/run_tests.sh <path-to-cdn_downloader_tests> <path-to-cdn_downloader>
#
# Exits non-zero on the first failing group so a regression is never hidden by
# a later pass.

set -u

TESTS_BIN="${1:-}"
PROBE_BIN="${2:-}"
HERE="$(cd "$(dirname "$0")" && pwd)"
SERVER="$HERE/fixture_server.py"

if [ -z "$TESTS_BIN" ] || [ -z "$PROBE_BIN" ]; then
    echo "usage: $0 <tests-binary> <probe-binary>" >&2
    exit 4
fi

failures=0

echo "== offline suite =="
"$TESTS_BIN" || failures=$((failures + 1))

start_server() {
    local mode="$1"
    local portfile
    portfile="$(mktemp)"
    python3 "$SERVER" --mode "$mode" --report-port "$portfile" 2>/dev/null &
    SERVER_PID=$!
    local waited=0
    while [ ! -s "$portfile" ] && [ $waited -lt 100 ]; do
        sleep 0.05
        waited=$((waited + 1))
    done
    SERVER_PORT="$(cat "$portfile")"
    rm -f "$portfile"
}

stop_server() {
    kill "$SERVER_PID" 2>/dev/null
    wait "$SERVER_PID" 2>/dev/null
}

echo
echo "== HTTP suite (redirects, Range, source parity) =="
start_server partial
if [ -z "${SERVER_PORT:-}" ]; then
    echo "FAIL: fixture server did not start" >&2
    failures=$((failures + 1))
else
    "$TESTS_BIN" --http "http://127.0.0.1:$SERVER_PORT" || failures=$((failures + 1))
fi
stop_server

echo
echo "== T8/T13 completeness through the probe binary =="

run_probe_mode() {
    local mode="$1"
    local expected="$2"
    start_server "$mode"
    if [ -z "${SERVER_PORT:-}" ]; then
        echo "FAIL: fixture server did not start ($mode)" >&2
        failures=$((failures + 1))
        return
    fi
    out=$("$PROBE_BIN" --client-dir /nonexistent \
        --versions-url "http://127.0.0.1:$SERVER_PORT/versions" \
        --cdn-base "http://127.0.0.1:$SERVER_PORT" \
        --cdn-path tpr/wow --probe --timeout 10 2>&1)
    code=$?
    stop_server
    echo "$out" | sed 's/^/    /'
    if [ "$code" -ne "$expected" ]; then
        echo "FAIL: mode $mode exited $code, expected $expected" >&2
        failures=$((failures + 1))
        return
    fi
    echo "    OK: mode $mode -> exit $code"
}

run_probe_mode partial 2
run_probe_mode complete 0
run_probe_mode invalid 3

echo
if [ "$failures" -ne 0 ]; then
    echo "RESULT: $failures group(s) failed" >&2
    exit 1
fi

echo "RESULT: all groups passed"
