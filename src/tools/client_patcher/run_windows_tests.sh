#!/usr/bin/env bash
# Run the Windows test suites under wine via ctest. Requires a prior
# build_windows.sh run (the CMake configure embeds the wine emulator
# through CMAKE_CROSSCOMPILING_EMULATOR).

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
BUILD_DIR="$SCRIPT_DIR/build-windows"

if [ ! -d "$BUILD_DIR" ]; then
    echo "build-windows/ not found; run build_windows.sh first." >&2
    exit 1
fi

export WINEDEBUG=${WINEDEBUG:--all}

ctest --test-dir "$BUILD_DIR" --output-on-failure
