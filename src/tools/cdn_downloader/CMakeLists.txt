# Standalone BFA CDN downloader.
#
# Fully independent of client_patcher: separate target, separate
# sources, no shared libraries, no runtime dependency in either
# direction.
#
# Builds inside the normal TrinityCore CMake hierarchy (TOOLS=ON) and
# standalone:
#   cmake -S . -B build -DDOWNLOADER_BUILD_TESTS=ON
#   cmake --build build -j && ctest --test-dir build --output-on-failure
#
# Requirements:
#   Linux:   g++ (C++11), OpenSSL (libcrypto), pthreads.
#   Windows: MSVC 2015+ or mingw-w64 g++ (C++11), OpenSSL, Winsock2
#            and the Win32 API only - no WSL/Cygwin/MSYS.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.10)
    project(cdn_downloader CXX)

    set(CMAKE_CXX_STANDARD 11)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)

    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
endif()

option(DOWNLOADER_BUILD_TESTS
    "Build the cdn_downloader test suites" OFF)

if(MSVC)
    add_compile_options(/W4 /WX)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

set(DOWNLOADER_SOURCES
    cdn_types.cpp
    archive_acquisition.cpp
    casc_storage.cpp
    cli.cpp
    encoding_table.cpp
    blte.cpp
    casc_index.cpp
    download_session.cpp
    exe_discovery.cpp
    file_backend.cpp
    http_client.cpp
    install_layout.cpp
    ngdp_parse.cpp
    ngdp_routes.cpp
    progress.cpp
)

# OpenSSL: prefer the TrinityCore dep interface target in-tree.
set(DOWNLOADER_WIN32_LIBS "")
if(WIN32)
    set(DOWNLOADER_WIN32_LIBS
        ws2_32 crypt32 bcrypt advapi32 user32)
endif()

if(TARGET openssl)
    set(DOWNLOADER_CRYPTO_LIB openssl)
else()
    find_package(OpenSSL REQUIRED)
    set(DOWNLOADER_CRYPTO_LIB OpenSSL::SSL OpenSSL::Crypto)
endif()

find_package(ZLIB REQUIRED)

add_executable(cdn_downloader
    ${DOWNLOADER_SOURCES}
    main.cpp
)

target_link_libraries(cdn_downloader
    PRIVATE ${DOWNLOADER_CRYPTO_LIB}
            ZLIB::ZLIB
            ${DOWNLOADER_WIN32_LIBS})

if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(cdn_downloader
        PRIVATE Threads::Threads)
endif()

if(TARGET trinity-core-interface)
    target_link_libraries(cdn_downloader
        PRIVATE trinity-core-interface)

    set_target_properties(cdn_downloader
        PROPERTIES FOLDER "tools")

    if(UNIX)
        install(TARGETS cdn_downloader DESTINATION bin)
    elseif(WIN32)
        install(TARGETS cdn_downloader
            DESTINATION "${CMAKE_INSTALL_PREFIX}")
    endif()
endif()

if(DOWNLOADER_BUILD_TESTS)
    enable_testing()

    add_executable(cdn_downloader_unit_tests
        ${DOWNLOADER_SOURCES}
        tests/unit_tests.cpp
    )
    target_include_directories(cdn_downloader_unit_tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cdn_downloader_unit_tests
        PRIVATE ${DOWNLOADER_CRYPTO_LIB}
                ZLIB::ZLIB
                ${DOWNLOADER_WIN32_LIBS})

    if(NOT WIN32)
        target_link_libraries(cdn_downloader_unit_tests
            PRIVATE Threads::Threads)
    endif()

    add_test(NAME cdn_downloader_unit_tests
        COMMAND cdn_downloader_unit_tests)

    # The HTTP integration suite runs against a local fixture server
    # (tests/fixture_server.py); it is driven by
    # tests/run_downloader_integration.sh rather than ctest, since
    # ctest should not depend on a Python side-process.
    add_executable(cdn_downloader_integration_tests
        ${DOWNLOADER_SOURCES}
        tests/integration_tests.cpp
    )
    target_include_directories(cdn_downloader_integration_tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cdn_downloader_integration_tests
        PRIVATE ${DOWNLOADER_CRYPTO_LIB}
                ZLIB::ZLIB
                ${DOWNLOADER_WIN32_LIBS})

    if(NOT WIN32)
        target_link_libraries(cdn_downloader_integration_tests
            PRIVATE Threads::Threads)
    endif()
endif()
