#!/usr/bin/env bash
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../../.." && pwd)

CXX=${CXX:-g++}
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/bfa-pe-image-tests.XXXXXX")

cleanup()
{
    rm -rf "$BUILD_DIR"
}

trap cleanup EXIT HUP INT TERM

cd "$ROOT_DIR"

echo "========== PE IMAGE TEST BUILD =========="
echo "Compiler: $CXX"
echo "Repository: $ROOT_DIR"

"$CXX" \
    -std=c++11 \
    -Wall \
    -Wextra \
    -Wpedantic \
    -Werror \
    src/tools/bfa_client_builder/pe_image.cpp \
    src/tools/bfa_client_builder/tests/pe_fixture.cpp \
    src/tools/bfa_client_builder/tests/pe_image_tests.cpp \
    -o "$BUILD_DIR/bfa_pe_image_tests"

echo
echo "========== PE IMAGE TEST EXECUTION =========="
"$BUILD_DIR/bfa_pe_image_tests"
