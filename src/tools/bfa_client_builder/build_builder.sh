#!/usr/bin/env bash
# Reproducible build of the BFA client patcher and inspector CLIs.
#
# Usage: build_builder.sh [output-dir]
#   output-dir defaults to <repo>/src/tools/bfa_client_builder/out

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../.." && pwd)

CXX=${CXX:-g++}
OUT_DIR=${1:-"$SCRIPT_DIR/out"}

mkdir -p "$OUT_DIR"

cd "$ROOT_DIR"

CXXFLAGS=(-std=c++11 -O2 -Wall -Wextra -Wpedantic -Werror)

echo "========== BUILD bfa_client_patcher =========="
"$CXX" "${CXXFLAGS[@]}" \
    src/tools/bfa_client_builder/pe_image.cpp \
    src/tools/bfa_client_builder/platform/filesystem_posix.cpp \
    src/tools/bfa_client_builder/patch_main.cpp \
    -lcrypto \
    -o "$OUT_DIR/bfa_client_patcher"

echo "========== BUILD bfa_client_inspector =========="
"$CXX" "${CXXFLAGS[@]}" \
    src/tools/bfa_client_builder/pe_image.cpp \
    src/tools/bfa_client_builder/inspect_main.cpp \
    -lcrypto \
    -o "$OUT_DIR/bfa_client_inspector"

echo
echo "Build outputs:"
echo "  $OUT_DIR/bfa_client_patcher"
echo "  $OUT_DIR/bfa_client_inspector"
