#include "../atomic_output.hpp"
#include "platform_test_utils.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
    bool readFile(
        const std::string& path,
        std::vector<uint8_t>& data)
    {
        return client_patcher::tests::readFileBytes(path, data);
    }

    bool testWritesCompleteFile(const std::string& directory)
    {
        const std::string path = directory + "/complete.bin";
        const std::vector<uint8_t> expected =
            {0x00, 0x41, 0x7F, 0x80, 0xFE, 0xFF};

        client_patcher::AtomicOutputError error;
        int systemError = 0;

        if (!client_patcher::writeFileAtomicallyNoReplace(
                path, expected, 0644, error, systemError))
            return false;

        std::vector<uint8_t> actual;

        if (!readFile(path, actual))
            return false;

        if (actual != expected)
            return false;

#ifdef _WIN32
        // Windows files inherit the directory ACL; POSIX permission
        // bits are not part of cross-platform determinism.
        return true;
#else
        return client_patcher::tests::fileModeBits(path) == 0644;
#endif
    }

    bool testEmptyFile(const std::string& directory)
    {
        const std::string path = directory + "/empty.bin";
        const std::vector<uint8_t> empty;

        client_patcher::AtomicOutputError error;
        int systemError = 0;

        if (!client_patcher::writeFileAtomicallyNoReplace(
                path, empty, 0600, error, systemError))
            return false;

        return client_patcher::tests::fileSizeBytes(path) == 0;
    }

    bool testExistingDestinationIsPreserved(
        const std::string& directory)
    {
        const std::string path = directory + "/existing.bin";
        const std::vector<uint8_t> original = {0x11, 0x22, 0x33};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC};

        if (!client_patcher::tests::writeFileBytes(path, original))
            return false;

        client_patcher::AtomicOutputError error;
        int systemError = 0;

        const bool written =
            client_patcher::writeFileAtomicallyNoReplace(
                path, replacement, 0644, error, systemError);

        if (written)
            return false;

        if (error != client_patcher::AtomicOutputError::PublishFailed)
            return false;

#ifdef _WIN32
        if (systemError != ERROR_ALREADY_EXISTS &&
            systemError != ERROR_FILE_EXISTS)
            return false;
#else
        if (systemError != EEXIST)
            return false;
#endif

        std::vector<uint8_t> actual;

        if (!readFile(path, actual))
            return false;

        return actual == original;
    }

    bool testInvalidDestinationDoesNotPublish(
        const std::string& directory)
    {
        const std::string path =
            directory + "/missing-parent/output.bin";
        const std::vector<uint8_t> data = {0x42};

        client_patcher::AtomicOutputError error;
        int systemError = 0;

        const bool written =
            client_patcher::writeFileAtomicallyNoReplace(
                path, data, 0644, error, systemError);

        if (written)
            return false;

        if (error != client_patcher::AtomicOutputError::
                         TemporaryFileCreationFailed)
            return false;

        return !client_patcher::tests::pathExists(path);
    }

    bool runTest(
        const char* name,
        bool (*test)(const std::string&),
        const std::string& directory)
    {
        const bool passed = test(directory);

        if (passed)
            std::cout << "[PASS] ";
        else
            std::cout << "[FAIL] ";

        std::cout << name << '\n';
        return passed;
    }
}

int main()
{
    const std::string testDirectory =
        client_patcher::tests::makeTempDirectory(
            "bfa-atomic-output");

    if (testDirectory.empty())
    {
        std::cerr << "Could not create test directory\n";
        return 1;
    }

    int passed = 0;
    int failed = 0;

    const bool results[] =
    {
        runTest("Complete file and permissions",
            testWritesCompleteFile, testDirectory),
        runTest("Empty file",
            testEmptyFile, testDirectory),
        runTest("Existing destination preserved",
            testExistingDestinationIsPreserved, testDirectory),
        runTest("Invalid destination rejected",
            testInvalidDestinationDoesNotPublish, testDirectory)
    };

    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); ++i)
    {
        if (results[i])
            ++passed;
        else
            ++failed;
    }

    client_patcher::tests::removeDirectoryRecursive(testDirectory);

    std::cout << "\nPassed: " << passed
              << "\nFailed: " << failed << '\n';

    if (failed != 0)
        return 1;

    return 0;
}
