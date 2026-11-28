# CMake toolchain file: cross-compile from Linux to native Windows
# x64 with mingw-w64. No POSIX emulation layer is involved; the
# resulting binaries use the native Win32 filesystem backend.
#
# Pair with:
#   -DOPENSSL_ROOT_DIR=<mingw openssl prefix>   (headers + libcrypto.a)
#   -DCMAKE_CROSSCOMPILING_EMULATOR=/usr/bin/wine  (to run tests via ctest)

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)

# "/" is appended so ONLY-mode searches can still resolve absolute
# host paths such as OPENSSL_ROOT_DIR (re-rooting under "/" is a
# no-op), while program lookup stays on the host.
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32 /)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Fully static C++ runtime linkage so test binaries run under wine
# (or on bare Windows) without shipping mingw runtime DLLs.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -static-libgcc -static-libstdc++")
