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
        return bfa_client_builder::tests::readFileBytes(path, data);
    }

    bool testWritesCompleteFile(const std::string& directory)
    {
        const std::string path = directory + "/complete.bin";
        const std::vector<uint8_t> expected =
            {0x00, 0x41, 0x7F, 0x80, 0xFE, 0xFF};

        bfa_client_builder::AtomicOutputError error;
        int systemError = 0;

        if (!bfa_client_builder::writeFileAtomicallyNoReplace(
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
        return bfa_client_builder::tests::fileModeBits(path) == 0644;
#endif
    }

    bool testEmptyFile(const std::string& directory)
    {
        const std::string path = directory + "/empty.bin";
        const std::vector<uint8_t> empty;

        bfa_client_builder::AtomicOutputError error;
        int systemError = 0;

        if (!bfa_client_builder::writeFileAtomicallyNoReplace(
                path, empty, 0600, error, systemError))
            return false;

        return bfa_client_builder::tests::fileSizeBytes(path) == 0;
    }

    bool testExistingDestinationIsPreserved(
        const std::string& directory)
    {
        const std::string path = directory + "/existing.bin";
        const std::vector<uint8_t> original = {0x11, 0x22, 0x33};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC};

        if (!bfa_client_builder::tests::writeFileBytes(path, original))
            return false;

        bfa_client_builder::AtomicOutputError error;
        int systemError = 0;

        const bool written =
            bfa_client_builder::writeFileAtomicallyNoReplace(
                path, replacement, 0644, error, systemError);

        if (written)
            return false;

        if (error != bfa_client_builder::AtomicOutputError::PublishFailed)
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

        bfa_client_builder::AtomicOutputError error;
        int systemError = 0;

        const bool written =
            bfa_client_builder::writeFileAtomicallyNoReplace(
                path, data, 0644, error, systemError);

        if (written)
            return false;

        if (error != bfa_client_builder::AtomicOutputError::
                         TemporaryFileCreationFailed)
            return false;

        return !bfa_client_builder::tests::pathExists(path);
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
        bfa_client_builder::tests::makeTempDirectory(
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

    bfa_client_builder::tests::removeDirectoryRecursive(testDirectory);

    std::cout << "\nPassed: " << passed
              << "\nFailed: " << failed << '\n';

    if (failed != 0)
        return 1;

    return 0;
}
