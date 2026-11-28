#!/usr/bin/env bash

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../../.." && pwd)

CXX=${CXX:-g++}
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/bfa-filesystem-backend-tests.XXXXXX")

cleanup()
{
    rm -rf "$BUILD_DIR"
}

trap cleanup EXIT HUP INT TERM

cd "$ROOT_DIR"

echo "========== FILESYSTEM BACKEND TEST BUILD =========="

"$CXX" \
    -std=c++11 \
    -Wall \
    -Wextra \
    -Wpedantic \
    -Werror \
    src/tools/bfa_client_builder/platform/filesystem_posix.cpp \
    src/tools/bfa_client_builder/tests/filesystem_backend_tests.cpp \
    -lcrypto \
    -pthread \
    -o "$BUILD_DIR/filesystem_backend_tests"

echo
echo "========== FILESYSTEM BACKEND TEST EXECUTION =========="

"$BUILD_DIR/filesystem_backend_tests"
