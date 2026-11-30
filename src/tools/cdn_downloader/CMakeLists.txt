# CDN tooling: source inspection, acquisition and format verification.
#
# Standalone:
#   cmake -S . -B build -DDOWNLOADER_BUILD_TESTS=ON
#   cmake --build build -j && ctest --test-dir build --output-on-failure
#
# In the TrinityCore tree (TOOLS=ON) it registers the probe binary only.
#
# Requirements: g++ with C++11, OpenSSL (libcrypto, libssl), zlib, pthreads.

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

option(DOWNLOADER_BUILD_TESTS "Build the cdn_downloader test binary" OFF)

if(MSVC)
    add_compile_options(/W4 /WX)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

set(DOWNLOADER_SOURCES
    acquisition.cpp
    acquisition_session.cpp
    archive_index.cpp
    archive_set.cpp
    blte.cpp
    cdn_endpoint.cpp
    cdn_route.cpp
    completeness.cpp
    http_client.cpp
    index_writer_v2.cpp
    materialize.cpp
    ngdp_source.cpp
)

set(WIN32_LIBS "")
if(WIN32)
    set(WIN32_LIBS ws2_32 crypt32 bcrypt advapi32 user32)
endif()

if(TARGET openssl)
    set(CRYPTO_LIBS openssl)
else()
    find_package(OpenSSL REQUIRED)
    set(CRYPTO_LIBS OpenSSL::SSL OpenSSL::Crypto)
endif()

find_package(ZLIB REQUIRED)

add_executable(cdn_downloader
    ${DOWNLOADER_SOURCES}
    main.cpp
)
target_link_libraries(cdn_downloader
    PRIVATE ${CRYPTO_LIBS} ZLIB::ZLIB ${WIN32_LIBS})

if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(cdn_downloader PRIVATE Threads::Threads)
endif()

if(TARGET trinity-core-interface)
    target_link_libraries(cdn_downloader PRIVATE trinity-core-interface)
    set_target_properties(cdn_downloader PROPERTIES FOLDER "tools")

    if(UNIX)
        install(TARGETS cdn_downloader DESTINATION bin)
    elseif(WIN32)
        install(TARGETS cdn_downloader DESTINATION "${CMAKE_INSTALL_PREFIX}")
    endif()
endif()

if(DOWNLOADER_BUILD_TESTS)
    enable_testing()

    add_executable(cdn_downloader_tests
        ${DOWNLOADER_SOURCES}
        tests/test_main.cpp
    )
    target_include_directories(cdn_downloader_tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(cdn_downloader_tests
        PRIVATE TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    target_link_libraries(cdn_downloader_tests
        PRIVATE ${CRYPTO_LIBS} ZLIB::ZLIB ${WIN32_LIBS})

    if(NOT WIN32)
        target_link_libraries(cdn_downloader_tests PRIVATE Threads::Threads)
    endif()

    add_test(NAME cdn_downloader_offline
        COMMAND cdn_downloader_tests)

    # The HTTP groups need tests/fixture_server.py, which ctest should not
    # own; tests/run_tests.sh drives both processes.
endif()
