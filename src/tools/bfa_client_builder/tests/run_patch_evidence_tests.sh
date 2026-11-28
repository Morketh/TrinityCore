#!/usr/bin/env bash

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../../.." && pwd)

CXX=${CXX:-g++}
BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/bfa-patch-evidence-tests.XXXXXX")

cleanup()
{
    rm -rf "$BUILD_DIR"
}

trap cleanup EXIT HUP INT TERM

cd "$ROOT_DIR"

echo "========== PATCH EVIDENCE TEST BUILD =========="

"$CXX" \
    -std=c++11 \
    -Wall \
    -Wextra \
    -Wpedantic \
    -Werror \
    src/tools/bfa_client_builder/pe_image.cpp \
    src/tools/bfa_client_builder/tests/patch_evidence_tests.cpp \
    -lcrypto \
    -o "$BUILD_DIR/patch_evidence_tests"

echo
echo "========== PATCH EVIDENCE TEST EXECUTION =========="

"$BUILD_DIR/patch_evidence_tests"
