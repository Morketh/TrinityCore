#!/usr/bin/env bash
# Reproducible build of the BFA client patcher and inspector CLIs.
#
# Usage: build_builder.sh [output-dir]
#   output-dir defaults to <repo>/src/tools/client_patcher/out

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/../../.." && pwd)

CXX=${CXX:-g++}
OUT_DIR=${1:-"$SCRIPT_DIR/out"}

mkdir -p "$OUT_DIR"

cd "$ROOT_DIR"

CXXFLAGS=(-std=c++11 -O2 -Wall -Wextra -Wpedantic -Werror)

echo "========== BUILD client_patcher =========="
"$CXX" "${CXXFLAGS[@]}" \
    src/tools/client_patcher/pe_image.cpp \
    src/tools/client_patcher/platform/filesystem_posix.cpp \
    src/tools/client_patcher/patch_main.cpp \
    -lcrypto \
    -o "$OUT_DIR/client_patcher"

echo "========== BUILD client_inspector =========="
"$CXX" "${CXXFLAGS[@]}" \
    src/tools/client_patcher/pe_image.cpp \
    src/tools/client_patcher/inspect_main.cpp \
    -lcrypto \
    -o "$OUT_DIR/client_inspector"

echo
echo "Build outputs:"
echo "  $OUT_DIR/client_patcher"
echo "  $OUT_DIR/client_inspector"
