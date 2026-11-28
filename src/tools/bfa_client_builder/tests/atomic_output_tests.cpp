#include "../atomic_output.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{
    bool readFile(
        const std::string& path,
        std::vector<uint8_t>& data)
    {
        std::ifstream input(path.c_str(), std::ios::binary);

        if (!input)
            return false;

        data.assign(
            std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>());

        return input.good() || input.eof();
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

        struct stat status;

        if (stat(path.c_str(), &status) != 0)
            return false;

        return (status.st_mode & 0777) == 0644;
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

        struct stat status;

        if (stat(path.c_str(), &status) != 0)
            return false;

        return status.st_size == 0;
    }

    bool testExistingDestinationIsPreserved(
        const std::string& directory)
    {
        const std::string path = directory + "/existing.bin";
        const std::vector<uint8_t> original = {0x11, 0x22, 0x33};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC};

        {
            std::ofstream output(path.c_str(), std::ios::binary);

            if (!output)
                return false;

            output.write(
                reinterpret_cast<const char*>(original.data()),
                static_cast<std::streamsize>(original.size()));

            if (!output)
                return false;
        }

        bfa_client_builder::AtomicOutputError error;
        int systemError = 0;

        const bool written =
            bfa_client_builder::writeFileAtomicallyNoReplace(
                path, replacement, 0644, error, systemError);

        if (written)
            return false;

        if (error != bfa_client_builder::AtomicOutputError::PublishFailed)
            return false;

        if (systemError != EEXIST)
            return false;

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

        return access(path.c_str(), F_OK) != 0;
    }

    bool runTest(
        const char* name,
        bool (*test)(const std::string&),
        const std::string& directory)
    {
        const bool passed = test(directory);

        std::cout << (passed ? "[PASS] " : "[FAIL] ")
                  << name << '\n';

        return passed;
    }
}

int main()
{
    char directoryTemplate[] = "/tmp/bfa-atomic-output.XXXXXX";
    char* directory = mkdtemp(directoryTemplate);

    if (directory == nullptr)
    {
        std::cerr << "Could not create test directory: "
                  << errno << '\n';
        return 1;
    }

    const std::string testDirectory(directory);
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

    const std::string cleanupCommand =
        "rm -rf '" + testDirectory + "'";
    std::system(cleanupCommand.c_str());

    std::cout << "\nPassed: " << passed
              << "\nFailed: " << failed << '\n';

    return failed == 0 ? 0 : 1;
}