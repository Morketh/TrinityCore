#include "../platform/filesystem.hpp"
#include "../executable_identity.hpp"
#include "platform_test_utils.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <thread>
#endif

// Backend-level tests for the platform filesystem interface. These
// exercise the atomic no-replace publication contract directly (not
// through the AtomicOutputError facade), including a true two-thread
// race onto the same previously nonexistent destination.

namespace
{
    using bfa_client_builder::platform::FilesystemError;

    std::vector<uint8_t> makePayload(size_t size, uint8_t fill)
    {
        std::vector<uint8_t> data(size, fill);

        // Make the payload non-uniform so truncation or byte slippage
        // would be detected by content comparison.
        for (size_t i = 0; i < size; i += 97)
            data[i] = static_cast<uint8_t>(fill ^ (i & 0xFF));

        return data;
    }

    std::string directory(const std::string& label)
    {
        const std::string path =
            bfa_client_builder::tests::makeTempDirectory(
                "bfa-backend-" + label);

        if (path.empty())
            std::cerr << "[FAIL] could not create temp directory\n";

        return path;
    }

    // 1. Complete output contents.
    bool testCompleteOutputContents()
    {
        const std::string dir = directory("complete");

        if (dir.empty())
            return false;

        const std::vector<uint8_t> payload = makePayload(1u << 20, 0xA5);
        const std::string path = dir + "/payload.bin";

        FilesystemError error = FilesystemError::None;
        int systemError = 0;

        const bool published =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                path, payload, 0644, error, systemError);

        std::vector<uint8_t> actual;
        const bool readable =
            bfa_client_builder::tests::readFileBytes(path, actual);

        const bool passed = published &&
            error == FilesystemError::None &&
            readable &&
            actual == payload;

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    // 2. Empty file output.
    bool testEmptyFileOutput()
    {
        const std::string dir = directory("empty");

        if (dir.empty())
            return false;

        const std::vector<uint8_t> empty;
        const std::string path = dir + "/empty.bin";

        FilesystemError error = FilesystemError::None;
        int systemError = 0;

        const bool published =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                path, empty, 0644, error, systemError);

        const bool passed = published &&
            bfa_client_builder::tests::pathExists(path) &&
            bfa_client_builder::tests::fileSizeBytes(path) == 0;

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    // 3/6/7. Existing destination preserved, no overwrite, no partial
    // publication.
    bool testExistingDestinationPreserved()
    {
        const std::string dir = directory("existing");

        if (dir.empty())
            return false;

        const std::string path = dir + "/locked.bin";
        const std::vector<uint8_t> original = makePayload(4096, 0x11);
        const std::vector<uint8_t> replacement = makePayload(8192, 0xEE);

        if (!bfa_client_builder::tests::writeFileBytes(path, original))
        {
            bfa_client_builder::tests::removeDirectoryRecursive(dir);
            return false;
        }

        FilesystemError error = FilesystemError::None;
        int systemError = 0;

        const bool published =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                path, replacement, 0644, error, systemError);

        std::vector<uint8_t> actual;
        const bool readable =
            bfa_client_builder::tests::readFileBytes(path, actual);

        const bool passed = !published &&
            error == FilesystemError::DestinationExists &&
            systemError != 0 &&
            readable &&
            actual == original;

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    // 4. Invalid destination rejection.
    bool testInvalidDestinationRejected()
    {
        const std::string dir = directory("invalid");

        if (dir.empty())
            return false;

        const std::vector<uint8_t> payload = makePayload(16, 0x42);

        FilesystemError error = FilesystemError::None;
        int systemError = 0;

        // Empty path.
        const bool emptyPublished =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                "", payload, 0644, error, systemError);

        if (emptyPublished || error != FilesystemError::EmptyPath)
        {
            bfa_client_builder::tests::removeDirectoryRecursive(dir);
            return false;
        }

        // Missing parent directory.
        error = FilesystemError::None;
        systemError = 0;

        const std::string missingPath =
            dir + "/missing-parent/output.bin";

        const bool missingPublished =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                missingPath, payload, 0644, error, systemError);

        const bool passed = !missingPublished &&
            error == FilesystemError::TemporaryFileCreationFailed &&
            !bfa_client_builder::tests::pathExists(missingPath);

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    // 5. Temporary file cleanup after failure and after success: the
    // directory must contain only the expected entries.
    bool testTemporaryFileCleanup()
    {
        const std::string dir = directory("cleanup");

        if (dir.empty())
            return false;

        const std::string path = dir + "/cleanup.bin";
        const std::vector<uint8_t> payload = makePayload(2048, 0x5C);

        if (!bfa_client_builder::tests::writeFileBytes(path, payload))
        {
            bfa_client_builder::tests::removeDirectoryRecursive(dir);
            return false;
        }

        // Refused publication must not leave a temporary file behind.
        FilesystemError error = FilesystemError::None;
        int systemError = 0;

        bfa_client_builder::platform::writeFileAtomicallyNoReplace(
            path, payload, 0644, error, systemError);

        std::vector<std::string> names =
            bfa_client_builder::tests::listDirectory(dir);

        if (names.size() != 1 || names[0] != "cleanup.bin")
        {
            bfa_client_builder::tests::removeDirectoryRecursive(dir);
            return false;
        }

        // Successful publication must leave only the destination.
        const std::string secondPath = dir + "/published.bin";

        const bool published =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                secondPath, payload, 0644, error, systemError);

        names = bfa_client_builder::tests::listDirectory(dir);

        bool sawPublished = false;
        bool sawOnlyExpected = true;

        for (size_t i = 0; i < names.size(); ++i)
        {
            if (names[i] == "published.bin")
                sawPublished = true;
            else if (names[i] != "cleanup.bin")
                sawOnlyExpected = false;
        }

        const bool passed = published &&
            sawPublished &&
            sawOnlyExpected &&
            names.size() == 2;

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    // 8. Output digest verification.
    bool testOutputDigestVerification()
    {
        const std::string dir = directory("digest");

        if (dir.empty())
            return false;

        const std::vector<uint8_t> payload = makePayload(65536, 0x3D);
        const std::string path = dir + "/digest.bin";

        FilesystemError error = FilesystemError::None;
        int systemError = 0;

        if (!bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                path, payload, 0644, error, systemError))
        {
            bfa_client_builder::tests::removeDirectoryRecursive(dir);
            return false;
        }

        std::vector<uint8_t> reread;

        if (!bfa_client_builder::tests::readFileBytes(path, reread))
        {
            bfa_client_builder::tests::removeDirectoryRecursive(dir);
            return false;
        }

        std::string sourceDigest;
        std::string publishedDigest;

        const bool passed =
            bfa_client_builder::computeSha256Hex(payload, sourceDigest) &&
            bfa_client_builder::computeSha256Hex(reread, publishedDigest) &&
            sourceDigest == publishedDigest &&
            !sourceDigest.empty();

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    // 9. Input immutability.
    bool testInputImmutability()
    {
        const std::string dir = directory("immutable");

        if (dir.empty())
            return false;

        const std::vector<uint8_t> payload = makePayload(32768, 0x77);
        const std::vector<uint8_t> snapshot = payload;
        const std::string path = dir + "/immutable.bin";

        FilesystemError error = FilesystemError::None;
        int systemError = 0;

        const bool published =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                path, payload, 0644, error, systemError);

        const bool passed = published && payload == snapshot;

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    // 10. Concurrency: two publications race onto the same previously
    // nonexistent destination; exactly one may succeed, and the winner
    // must be byte-complete.
    struct RaceArgument
    {
        std::string path;
        std::vector<uint8_t> payload;
        std::atomic<bool>* startFlag;
        bool published;
        FilesystemError error;
        int systemError;
    };

    void raceWorker(RaceArgument* argument)
    {
        while (!argument->startFlag->load())
        {
            // Busy-wait for the shared start signal so both workers
            // hit the publication primitive simultaneously.
        }

        argument->published =
            bfa_client_builder::platform::writeFileAtomicallyNoReplace(
                argument->path,
                argument->payload,
                0644,
                argument->error,
                argument->systemError);
    }

#ifdef _WIN32
    DWORD WINAPI raceThread(LPVOID parameter)
    {
        raceWorker(static_cast<RaceArgument*>(parameter));
        return 0;
    }
#else
    void raceThread(RaceArgument* parameter)
    {
        raceWorker(parameter);
    }
#endif

    bool runSingleRace(const std::string& dir, size_t iteration)
    {
        const std::string path =
            dir + "/race-" + std::to_string(iteration) + ".bin";

        std::atomic<bool> startFlag(false);

        RaceArgument first;
        first.path = path;
        first.payload = makePayload(100000, 0xA1);
        first.startFlag = &startFlag;
        first.published = true;
        first.error = FilesystemError::None;
        first.systemError = 0;

        RaceArgument second;
        second.path = path;
        second.payload = makePayload(200000, 0xB2);
        second.startFlag = &startFlag;
        second.published = true;
        second.error = FilesystemError::None;
        second.systemError = 0;

#ifdef _WIN32
        const HANDLE firstThread = CreateThread(
            nullptr, 0, raceThread, &first, 0, nullptr);
        const HANDLE secondThread = CreateThread(
            nullptr, 0, raceThread, &second, 0, nullptr);

        if (firstThread == nullptr || secondThread == nullptr)
        {
            if (firstThread != nullptr)
                CloseHandle(firstThread);
            if (secondThread != nullptr)
                CloseHandle(secondThread);
            return false;
        }

        startFlag.store(true);

        WaitForSingleObject(firstThread, INFINITE);
        WaitForSingleObject(secondThread, INFINITE);
        CloseHandle(firstThread);
        CloseHandle(secondThread);
#else
        std::thread firstWorker(raceThread, &first);
        std::thread secondWorker(raceThread, &second);

        startFlag.store(true);

        firstWorker.join();
        secondWorker.join();
#endif

        size_t successes = 0;

        if (first.published)
            ++successes;

        if (second.published)
            ++successes;

        if (successes != 1)
        {
            std::cerr << "  race iteration " << iteration
                      << ": successes=" << successes << '\n';
            return false;
        }

        // The loser must report an existing-destination (or equivalent
        // publication) error, and the winner must be byte-identical to
        // its complete payload.
        const RaceArgument* loser = &second;
        const RaceArgument* winner = &first;

        if (!first.published)
        {
            loser = &first;
            winner = &second;
        }

        if (loser->error != FilesystemError::DestinationExists &&
            loser->error != FilesystemError::PublishFailed)
        {
            std::cerr << "  race iteration " << iteration
                      << ": loser reported no publication error\n";
            return false;
        }

        std::vector<uint8_t> actual;

        if (!bfa_client_builder::tests::readFileBytes(path, actual))
            return false;

        return actual == winner->payload;
    }

    bool testConcurrentPublicationRace()
    {
        const std::string dir = directory("race");

        if (dir.empty())
            return false;

        bool passed = true;

        for (size_t iteration = 0; iteration < 20 && passed; ++iteration)
            passed = runSingleRace(dir, iteration);

        bfa_client_builder::tests::removeDirectoryRecursive(dir);
        return passed;
    }

    bool runTest(const char* name, bool (*test)())
    {
        const bool passed = test();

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
    int passed = 0;
    int failed = 0;

    const bool results[] =
    {
        runTest("Complete output contents", testCompleteOutputContents),
        runTest("Empty file output", testEmptyFileOutput),
        runTest("Existing destination preserved (no overwrite, no partial publication)", testExistingDestinationPreserved),
        runTest("Invalid destination rejected", testInvalidDestinationRejected),
        runTest("Temporary file cleanup after failure and success", testTemporaryFileCleanup),
        runTest("Output digest verification", testOutputDigestVerification),
        runTest("Input immutability", testInputImmutability),
        runTest("Concurrent publication race (exactly one winner)", testConcurrentPublicationRace)
    };

    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); ++i)
    {
        if (results[i])
            ++passed;
        else
            ++failed;
    }

    std::cout << "\nPassed: " << passed
              << "\nFailed: " << failed << '\n';

    if (failed != 0)
        return 1;

    std::cout << "ALL FILESYSTEM BACKEND TESTS PASSED\n";
    return 0;
}
