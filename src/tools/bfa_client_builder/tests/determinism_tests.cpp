#include "../patch_catalog.hpp"
#include "../patch_pipeline.hpp"
#include "pe_fixture.hpp"
#include "platform_test_utils.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

// Cross-platform determinism test.
//
// The same synthetic PE fixture (production-accurate section table,
// zero-filled image) carries the verified P004, P006, P007, and P008
// original bytes at their production file offsets. The real production
// catalog is run through the full transactional pipeline. The resulting
// output digest must be identical on every platform: filesystem
// permissions and metadata are deliberately excluded from this comparison.

using namespace bfa_client_builder;

namespace
{
    // Digest of the patched fixture, computed from the byte-level
    // definition of P004 + P006 + P007 + P008 applied to
    // makeBfa35662Fixture(). Independently reproduced by a Python
    // reconstruction of the fixture bytes; the Windows build must produce
    // the identical value.
    const char* const ExpectedFixtureDigest =
        "ed81698543fad5a65430b903d0899c3c1de0214fedc961bdfa59d8e4d1cdfca9";

    // Documentation-only hostname; production addresses are runtime input.
    const char* const TestCdnServer = "cdn.example.test";

    const size_t P004FileOffset = 0x2372408;
    const size_t P006FileOffset = 0x22DD008;
    const size_t P007FileOffset = 0x212C250;
    const size_t P008FileOffset = 0x212C280;

    bool runDeterminismCheck(std::string& actualDigest)
    {
        std::vector<uint8_t> fixtureData =
            tests::makeBfa35662Fixture();

        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries(TestCdnServer);

        if (entries.size() != 4)
            return false;

        // Plant the verified original bytes at production offsets so
        // the catalog's exact-byte preconditions hold in the fixture.
        for (size_t i = 0; i < entries.size(); ++i)
        {
            size_t fileOffset = 0;

            if (entries[i].operation.patchId == "P004")
                fileOffset = P004FileOffset;
            else if (entries[i].operation.patchId == "P006")
                fileOffset = P006FileOffset;
            else if (entries[i].operation.patchId == "P007")
                fileOffset = P007FileOffset;
            else if (entries[i].operation.patchId == "P008")
                fileOffset = P008FileOffset;
            else
                return false;

            const std::vector<uint8_t>& original =
                entries[i].operation.expectedOriginal;

            if (fixtureData.size() < fileOffset + original.size())
                return false;

            std::memcpy(
                fixtureData.data() + fileOffset,
                original.data(),
                original.size());
        }

        PeImage image;
        PeParseError parseError = PeParseError::None;

        if (!parsePeImage(fixtureData, image, parseError))
            return false;

        std::vector<PatchOperation> operations;
        std::vector<PatchEvidence> evidence;

        for (size_t i = 0; i < entries.size(); ++i)
        {
            operations.push_back(entries[i].operation);
            evidence.push_back(entries[i].evidence);
        }

        const std::string directory =
            tests::makeTempDirectory("bfa-determinism");

        if (directory.empty())
            return false;

        const std::string outputPath = directory + "/determinism.exe";

        PatchPipelineReport report;
        PatchPipelineError pipelineError = PatchPipelineError::None;
        PatchPlanError planError = PatchPlanError::None;
        PatchTargetError targetError = PatchTargetError::None;
        PatchEvidenceError evidenceError = PatchEvidenceError::None;
        AtomicOutputError outputError = AtomicOutputError::None;
        size_t failedOperationIndex = static_cast<size_t>(-1);
        size_t failedEvidenceIndex = static_cast<size_t>(-1);
        int systemError = 0;

        const bool built = buildPatchedExecutable(
            fixtureData,
            image,
            operations,
            evidence,
            outputPath,
            0644,
            report,
            pipelineError,
            failedOperationIndex,
            planError,
            targetError,
            evidenceError,
            failedEvidenceIndex,
            outputError,
            systemError);

        if (!built)
        {
            std::cerr << "Pipeline error: "
                      << patchPipelineErrorMessage(pipelineError)
                      << '\n';
            tests::removeDirectoryRecursive(directory);
            return false;
        }

        // Digest of the published file as re-read from disk.
        std::vector<uint8_t> published;

        if (!tests::readFileBytes(outputPath, published))
        {
            tests::removeDirectoryRecursive(directory);
            return false;
        }

        std::string publishedDigest;

        if (!computeSha256Hex(published, publishedDigest))
        {
            tests::removeDirectoryRecursive(directory);
            return false;
        }

        const bool consistent =
            publishedDigest == report.outputSha256 &&
            report.verifiedOnDisk &&
            report.appliedPatches.size() == 4 &&
            published.size() == fixtureData.size();

        tests::removeDirectoryRecursive(directory);

        actualDigest = publishedDigest;
        return consistent;
    }
}

int main()
{
    std::string actualDigest;

    if (!runDeterminismCheck(actualDigest))
    {
        std::cout << "[FAIL] Deterministic fixture patch pipeline\n";
        std::cout << "\nPassed: 0\nFailed: 1\n";
        return 1;
    }

    std::cout << "DETERMINISM_SHA256 " << actualDigest << '\n';

    const std::string expected(ExpectedFixtureDigest);
    bool passed = true;

    if (actualDigest != expected)
    {
        std::cout << "[FAIL] Deterministic fixture patch pipeline\n";
        std::cout << "  expected: " << expected << '\n';
        std::cout << "  actual:   " << actualDigest << '\n';
        passed = false;
    }
    else
    {
        std::cout << "[PASS] Deterministic fixture patch pipeline\n";
    }

    if (!passed)
    {
        std::cout << "\nPassed: 0\nFailed: 1\n";
        return 1;
    }

    std::cout << "\nPassed: 1\nFailed: 0\n";
    std::cout << "ALL DETERMINISM TESTS PASSED\n";
    return 0;
}
