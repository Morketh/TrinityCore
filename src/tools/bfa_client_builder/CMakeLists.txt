# BFA 8.3.7 build 35662 client patch builder.
#
# Builds inside the normal TrinityCore CMake hierarchy (TOOLS=ON):
#   cmake -S . -B build -DTOOLS=1 && cmake --build build --target bfa_client_patcher
#
# And standalone from this directory:
#   cmake -S . -B build -DBFA_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release
#   cmake --build build -j && ctest --test-dir build --output-on-failure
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
#            libcrypto recommended), Win32 API only - no WSL/Cygwin/MSYS.
#
# The *.sh scripts in this directory are optional development/test
# launchers; production builds use this CMake file.

# Standalone mode: this directory is the top-level project.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.10)
    project(bfa_client_builder CXX)

    set(CMAKE_CXX_STANDARD 11)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)

    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
endif()

option(BFA_BUILD_TESTS "Build the bfa_client_builder test suites" OFF)

# The builder holds itself to a stricter warning policy than the
# TrinityCore default: warnings are errors here, in both build modes.
if(MSVC)
    add_compile_options(/W4 /WX)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

if(WIN32)
    set(BFA_PLATFORM_BACKEND platform/filesystem_windows.cpp)
else()
    set(BFA_PLATFORM_BACKEND platform/filesystem_posix.cpp)
endif()

set(BFA_CORE_SOURCES
    pe_image.cpp
    ${BFA_PLATFORM_BACKEND}
)

# OpenSSL: inside the TrinityCore tree, link its dep interface target;
# standalone, use find_package. Static OpenSSL on Windows additionally
# pulls in these system libraries.
set(BFA_WIN32_CRYPTO_LIBS "")
if(WIN32)
    set(BFA_WIN32_CRYPTO_LIBS bcrypt crypt32 ws2_32 advapi32 user32)
endif()

if(TARGET openssl)
    set(BFA_CRYPTO_LIBS openssl)
else()
    find_package(OpenSSL REQUIRED)
    set(BFA_CRYPTO_LIBS OpenSSL::Crypto ${BFA_WIN32_CRYPTO_LIBS})
endif()

add_executable(bfa_client_patcher
    ${BFA_CORE_SOURCES}
    patch_main.cpp
    preflight.cpp
)
target_link_libraries(bfa_client_patcher PRIVATE ${BFA_CRYPTO_LIBS})

add_executable(bfa_client_inspector
    ${BFA_CORE_SOURCES}
    inspect_main.cpp
)
target_link_libraries(bfa_client_inspector PRIVATE ${BFA_CRYPTO_LIBS})

# TrinityCore conventions when building inside the tree.
if(TARGET trinity-core-interface)
    foreach(bfa_tool_target bfa_client_patcher bfa_client_inspector)
        target_link_libraries(${bfa_tool_target}
            PRIVATE trinity-core-interface)
        set_target_properties(${bfa_tool_target}
            PROPERTIES FOLDER "tools")

        if(UNIX)
            install(TARGETS ${bfa_tool_target} DESTINATION bin)
        elseif(WIN32)
            install(TARGETS ${bfa_tool_target}
                DESTINATION "${CMAKE_INSTALL_PREFIX}")
        endif()
    endforeach()
endif()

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
        target_link_libraries(${suite} PRIVATE ${BFA_CRYPTO_LIBS})

        if(NOT WIN32)
            find_package(Threads REQUIRED)
            target_link_libraries(${suite} PRIVATE Threads::Threads)
        endif()

        if(TARGET trinity-core-interface)
            set_target_properties(${suite}
                PROPERTIES FOLDER "tools/bfa_client_builder_tests")
        endif()

        add_test(NAME ${suite} COMMAND ${suite})
    endforeach()
endif()
