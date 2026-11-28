#!/usr/bin/env bash
# Optional development test launcher for the BFA CDN downloader.
# Production builds use the TrinityCore CMake hierarchy; this script
# is a convenience for running the unit and fixture-server-backed
# integration suites on Linux.

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../../.." && pwd)
SOURCE_DIR="$ROOT_DIR/src/tools/bfa_cdn_downloader"

CXX=${CXX:-g++}
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/bfa-cdn-downloader-tests.XXXXXX")
FIXTURE_DIR="$BUILD_DIR/fixture"
WORK_DIR="$BUILD_DIR/work"
PORT=${PORT:-18662}

cleanup()
{
    if [ -n "${SERVER_PID:-}" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    rm -rf "$BUILD_DIR"
}

trap cleanup EXIT HUP INT TERM

mkdir -p "$FIXTURE_DIR" "$WORK_DIR"

cd "$ROOT_DIR"

CXXFLAGS=(-std=c++11 -Wall -Wextra -Wpedantic -Werror)

SOURCES=(
    "$SOURCE_DIR/cdn_types.cpp"
    "$SOURCE_DIR/cli.cpp"
    "$SOURCE_DIR/blte.cpp"
    "$SOURCE_DIR/casc_index.cpp"
    "$SOURCE_DIR/download_session.cpp"
    "$SOURCE_DIR/exe_discovery.cpp"
    "$SOURCE_DIR/file_backend.cpp"
    "$SOURCE_DIR/http_client.cpp"
    "$SOURCE_DIR/ngdp_parse.cpp"
)

echo "========== CDN DOWNLOADER TEST BUILD =========="

"$CXX" "${CXXFLAGS[@]}" -I "$SOURCE_DIR" \
    "${SOURCES[@]}" \
    "$SOURCE_DIR/tests/unit_tests.cpp" \
    -lssl -lcrypto -lpthread \
    -o "$BUILD_DIR/unit_tests"

"$CXX" "${CXXFLAGS[@]}" -I "$SOURCE_DIR" \
    "${SOURCES[@]}" \
    "$SOURCE_DIR/tests/integration_tests.cpp" \
    -lssl -lcrypto -lpthread \
    -o "$BUILD_DIR/integration_tests"

echo
echo "========== UNIT TESTS =========="
"$BUILD_DIR/unit_tests"

echo
echo "========== FIXTURE SERVER =========="
python3 "$SOURCE_DIR/tests/fixture_server.py" "$PORT" "$FIXTURE_DIR" &
SERVER_PID=$!

for _ in $(seq 1 50); do
    if [ -f "$FIXTURE_DIR/server.ready" ]; then
        break
    fi
    sleep 0.1
done

if [ ! -f "$FIXTURE_DIR/server.ready" ]; then
    echo "Fixture server failed to start" >&2
    exit 1
fi

echo "Fixture server ready on 127.0.0.1:$PORT"
echo
echo "========== INTEGRATION TESTS =========="
"$BUILD_DIR/integration_tests" "$PORT" "$FIXTURE_DIR" "$WORK_DIR"
