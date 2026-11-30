#!/usr/bin/env bash
# Cross-compile the builder + test suites for native Windows x64 using
# mingw-w64, driven through CMake with the bundled toolchain file.
#
# Requirements (Linux host):
#   - mingw-w64 g++ (x86_64-w64-mingw32-g++)
#   - a mingw OpenSSL prefix with include/ and lib/libcrypto.a, e.g.
#     extracted from the msys2 mingw-w64-x86_64-openssl package
#     (default: $HOME/.local/opt/mingw-openssl, override with
#     OPENSSL_ROOT_DIR)
#
# Output: build-windows/ under this directory. Run the tests with
# run_windows_tests.sh (requires wine).

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

OPENSSL_ROOT_DIR=${OPENSSL_ROOT_DIR:-"$HOME/.local/opt/mingw-openssl"}
BUILD_DIR="$SCRIPT_DIR/build-windows"
WINE=${WINE:-/usr/bin/wine}

cmake -S "$SCRIPT_DIR" -B "$BUILD_DIR" \
    -DCMAKE_TOOLCHAIN_FILE="$SCRIPT_DIR/cmake/mingw-w64-x86_64.cmake" \
    -DPATCHER_BUILD_TESTS=ON \
    -DOPENSSL_ROOT_DIR="$OPENSSL_ROOT_DIR" \
    -DOPENSSL_USE_STATIC_LIBS=ON \
    -DCMAKE_CROSSCOMPILING_EMULATOR="$WINE"

cmake --build "$BUILD_DIR" -j"$(nproc)"

echo
echo "Windows build outputs:"
ls "$BUILD_DIR"/*.exe
