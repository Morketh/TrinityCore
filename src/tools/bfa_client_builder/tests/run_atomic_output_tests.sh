#!/usr/bin/env bash

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../../.." && pwd)

CXX=${CXX:-g++}
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/bfa-atomic-output-tests.XXXXXX")

cleanup()
{
    rm -rf "$BUILD_DIR"
}

trap cleanup EXIT HUP INT TERM

cd "$ROOT_DIR"

echo "========== ATOMIC OUTPUT TEST BUILD =========="

"$CXX" \
    -std=c++11 \
    -Wall \
    -Wextra \
    -Wpedantic \
    -Werror \
    src/tools/bfa_client_builder/platform/filesystem_posix.cpp \
    src/tools/bfa_client_builder/tests/atomic_output_tests.cpp \
    -o "$BUILD_DIR/atomic_output_tests"

echo
echo "========== ATOMIC OUTPUT TEST EXECUTION =========="

"$BUILD_DIR/atomic_output_tests"