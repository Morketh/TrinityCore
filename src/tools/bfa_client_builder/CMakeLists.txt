# Standalone CMake project for the BFA 8.3.7 client patch builder.
#
# Deliberately NOT wired into the TrinityCore superbuild: configure
# directly from this directory.
#
# Linux:
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build -j
#   ctest --test-dir build --output-on-failure        # with -DBFA_BUILD_TESTS=ON
#
# Native Windows (MSVC or MinGW), with OpenSSL available:
#   cmake -S . -B build -DBFA_BUILD_TESTS=ON -DOPENSSL_ROOT_DIR=<openssl-prefix>
#   cmake --build build --config Release
#   ctest --test-dir build -C Release --output-on-failure
#
# Cross-compile from Linux with mingw-w64 (tests run under wine via
# CMAKE_CROSSCOMPILING_EMULATOR):
#   cmake -S . -B build-windows \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake \
#     -DBFA_BUILD_TESTS=ON \
#     -DOPENSSL_ROOT_DIR=$HOME/.local/opt/mingw-openssl \
#     -DCMAKE_CROSSCOMPILING_EMULATOR=/usr/bin/wine
#   cmake --build build-windows -j
#   ctest --test-dir build-windows --output-on-failure
#
# Requirements per OS:
#   Linux:   g++ (C++11), OpenSSL libcrypto dev headers, pthreads.
#   Windows: MSVC 2015+ or mingw-w64 g++ (C++11), OpenSSL (static
#            libcrypto recommended), Win32 API only — no WSL/Cygwin/MSYS.

cmake_minimum_required(VERSION 3.10)

project(bfa_client_builder CXX)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(BFA_BUILD_TESTS "Build the bfa_client_builder test suites" OFF)

if(MSVC)
    add_compile_options(/W4 /WX)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

find_package(OpenSSL REQUIRED)

if(WIN32)
    set(BFA_PLATFORM_BACKEND platform/filesystem_windows.cpp)
else()
    set(BFA_PLATFORM_BACKEND platform/filesystem_posix.cpp)
endif()

set(BFA_CORE_SOURCES
    pe_image.cpp
    ${BFA_PLATFORM_BACKEND}
)

# Static OpenSSL on Windows pulls in these system libraries.
set(BFA_WIN32_CRYPTO_LIBS "")
if(WIN32)
    set(BFA_WIN32_CRYPTO_LIBS bcrypt crypt32 ws2_32 advapi32 user32)
endif()

add_executable(bfa_client_patcher
    ${BFA_CORE_SOURCES}
    patch_main.cpp
)
target_link_libraries(bfa_client_patcher PRIVATE
    OpenSSL::Crypto ${BFA_WIN32_CRYPTO_LIBS})

add_executable(bfa_client_inspector
    ${BFA_CORE_SOURCES}
    inspect_main.cpp
)
target_link_libraries(bfa_client_inspector PRIVATE
    OpenSSL::Crypto ${BFA_WIN32_CRYPTO_LIBS})

if(BFA_BUILD_TESTS)
    enable_testing()

    set(BFA_TEST_SUITES
        pe_image_tests
        atomic_output_tests
        filesystem_backend_tests
        patch_evidence_tests
        patch_catalog_tests
        patch_pipeline_tests
        determinism_tests
    )

    foreach(suite ${BFA_TEST_SUITES})
        add_executable(${suite}
            ${BFA_CORE_SOURCES}
            tests/pe_fixture.cpp
            tests/${suite}.cpp
        )
        target_include_directories(${suite} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

        target_link_libraries(${suite} PRIVATE
            OpenSSL::Crypto ${BFA_WIN32_CRYPTO_LIBS})

        if(NOT WIN32)
            find_package(Threads REQUIRED)
            target_link_libraries(${suite} PRIVATE Threads::Threads)
        endif()

        add_test(NAME ${suite} COMMAND ${suite})
    endforeach()
endif()
