#include "../patch_catalog.hpp"
#include "../patch_plan.hpp"
#include "../patch_target.hpp"
#include "pe_fixture.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace bfa_client_builder;

namespace
{
    // Independently hardcoded expected literals. These deliberately do
    // not reuse the catalog constants so a catalog typo fails the test.
    const char* const ExpectedP006Original =
        "Software\\Blizzard Entertainment\\Battle.net\\Launch Options\\";

    const char* const ExpectedP006Replacement =
        "Software\\AscEmu Server Emulator\\Battle.net\\Launch Options\\";

    const char* const ExpectedP004Original =
        "http://nydus.battle.net/Bnet/zxx/client/bgs-key-fingerprint";

    const char* const ExpectedP004ReplacementText =
        "http://127.0.0.1:1/Bnet/client/bgs-key-fingerprint";

    const uint32_t ExpectedP006Rva = 0x22DE208;
    const size_t ExpectedP006FileOffset = 0x22DD008;
    const size_t ExpectedP006Footprint = 58;

    const uint32_t ExpectedP004Rva = 0x2373608;
    const size_t ExpectedP004FileOffset = 0x2372408;
    const size_t ExpectedP004Footprint = 59;

    std::vector<uint8_t> toBytes(const char* text)
    {
        const std::string value(text);
        return std::vector<uint8_t>(value.begin(), value.end());
    }

    const CatalogEntry* findEntry(
        const std::vector<CatalogEntry>& entries,
        const std::string& patchId)
    {
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (entries[i].operation.patchId == patchId)
                return &entries[i];
        }

        return nullptr;
    }

    // Requirement 1: P006 is present in the production catalog.
    bool testP006PresentInCatalog()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();

        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        // P004 must remain present and ordered first.
        if (entries.size() != 2)
            return false;

        if (entries[0].operation.patchId != "P004")
            return false;

        return entries[1].operation.patchId == "P006";
    }

    // Requirement 2: catalog evidence matches the catalog operations.
    bool testCatalogEvidenceMatchesOperations()
    {
        const std::vector<PatchOperation> operations =
            verifiedPatchCatalog();
        const std::vector<PatchEvidence> evidence =
            verifiedPatchEvidenceCatalog();

        PatchEvidenceError error = PatchEvidenceError::None;
        size_t failedIndex = static_cast<size_t>(-1);

        return validatePatchEvidenceCatalog(
            operations, evidence, error, failedIndex) &&
            error == PatchEvidenceError::None &&
            failedIndex == static_cast<size_t>(-1);
    }

    // Requirement 3: the original bytes match the expected exact bytes.
    bool testP006OriginalBytesExact()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        return entry->operation.expectedOriginal ==
            toBytes(ExpectedP006Original);
    }

    // Requirement 4: the replacement matches the approved exact text.
    bool testP006ReplacementBytesExact()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        return entry->operation.replacement ==
            toBytes(ExpectedP006Replacement);
    }

    // Requirement 5: exactly one trailing backslash.
    bool testP006SingleTrailingBackslash()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        const std::vector<uint8_t>& replacement =
            entry->operation.replacement;

        if (replacement.size() < 2)
            return false;

        if (replacement[replacement.size() - 1] != '\\')
            return false;

        return replacement[replacement.size() - 2] != '\\';
    }

    // Requirement 6: original and replacement lengths are identical.
    bool testP006LengthsIdentical()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        if (entry->operation.expectedOriginal.size() !=
            entry->operation.replacement.size())
            return false;

        if (entry->operation.expectedOriginal.size() !=
            ExpectedP006Footprint)
            return false;

        return entry->operation.rva == ExpectedP006Rva;
    }

    // Requirement 7: NUL termination and padding conventions.
    bool testTerminationAndPaddingConvention()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();

        const CatalogEntry* p006 = findEntry(entries, "P006");
        const CatalogEntry* p004 = findEntry(entries, "P004");

        if (p006 == nullptr || p004 == nullptr)
            return false;

        // P006 fills its footprint exactly: no embedded or trailing NUL
        // inside the replacement vector; the on-disk terminator at
        // index 58 is outside the patched range and stays untouched.
        for (size_t i = 0; i < p006->operation.replacement.size(); ++i)
        {
            if (p006->operation.replacement[i] == 0x00)
                return false;
        }

        // P004 convention: shorter replacement NUL-padded in place.
        const std::vector<uint8_t> replacementText =
            toBytes(ExpectedP004ReplacementText);

        if (p004->operation.replacement.size() != ExpectedP004Footprint)
            return false;

        for (size_t i = 0; i < replacementText.size(); ++i)
        {
            if (p004->operation.replacement[i] != replacementText[i])
                return false;
        }

        for (size_t i = replacementText.size();
            i < ExpectedP004Footprint; ++i)
        {
            if (p004->operation.replacement[i] != 0x00)
                return false;
        }

        return true;
    }

    // Requirement 10: existing P004 entry remains unchanged.
    bool testP004EntryUnchanged()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P004");

        if (entry == nullptr)
            return false;

        if (entry->operation.rva != ExpectedP004Rva)
            return false;

        if (entry->operation.expectedOriginal !=
            toBytes(ExpectedP004Original))
            return false;

        std::vector<uint8_t> expectedReplacement =
            toBytes(ExpectedP004ReplacementText);
        expectedReplacement.resize(ExpectedP004Footprint, 0x00);

        if (entry->operation.replacement != expectedReplacement)
            return false;

        if (entry->evidence.patchId != "P004")
            return false;

        return entry->evidence.rva == ExpectedP004Rva;
    }

    struct FixtureEnvironment
    {
        std::vector<uint8_t> data;
        PeImage image;

        bool initialize()
        {
            data = bfa_client_builder::tests::makeBfa35662Fixture();

            // Plant the verified P006 original bytes at the production
            // file offset inside the section-table-accurate fixture.
            const std::vector<uint8_t> original =
                toBytes(ExpectedP006Original);

            if (data.size() <
                ExpectedP006FileOffset + original.size() + 1)
                return false;

            std::memcpy(
                data.data() + ExpectedP006FileOffset,
                original.data(),
                original.size());

            // Preserve the NUL terminator immediately after the field.
            data[ExpectedP006FileOffset + original.size()] = 0x00;

            PeParseError parseError = PeParseError::None;
            return parsePeImage(data, image, parseError);
        }
    };

    // Requirement 8: the patch target resolves to the expected file
    // offset through the production section table.
    bool testP006ResolvesToExpectedFileOffset()
    {
        FixtureEnvironment environment;

        if (!environment.initialize())
            return false;

        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        size_t offset = 0;
        PatchTargetError targetError = PatchTargetError::None;

        if (!validatePatchTarget(
                environment.data,
                environment.image,
                entry->operation.rva,
                entry->operation.expectedOriginal,
                entry->operation.replacement,
                offset,
                targetError))
            return false;

        return offset == ExpectedP006FileOffset;
    }

    // Requirement 9: applying P006 changes only its intended target
    // range and nothing else in the image.
    bool testP006ApplicationChangesOnlyTargetRange()
    {
        FixtureEnvironment environment;

        if (!environment.initialize())
            return false;

        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        std::vector<uint8_t> workingData = environment.data;
        const std::vector<uint8_t> pristine = environment.data;

        std::vector<PatchOperation> operations;
        operations.push_back(entry->operation);

        std::vector<AppliedPatch> appliedPatches;
        size_t failedOperationIndex = static_cast<size_t>(-1);
        PatchPlanError planError = PatchPlanError::None;
        PatchTargetError targetError = PatchTargetError::None;

        if (!applyPatchPlan(
                workingData,
                environment.image,
                operations,
                appliedPatches,
                failedOperationIndex,
                planError,
                targetError))
            return false;

        if (appliedPatches.size() != 1)
            return false;

        if (appliedPatches[0].fileOffset != ExpectedP006FileOffset)
            return false;

        if (appliedPatches[0].rva != ExpectedP006Rva)
            return false;

        if (workingData.size() != pristine.size())
            return false;

        // Full-image diff: every changed byte must lie inside the
        // 58-byte target range and equal the approved replacement.
        const std::vector<uint8_t> replacement =
            toBytes(ExpectedP006Replacement);

        for (size_t i = 0; i < workingData.size(); ++i)
        {
            const bool changed = workingData[i] != pristine[i];
            const bool insideRange =
                i >= ExpectedP006FileOffset &&
                i < ExpectedP006FileOffset + ExpectedP006Footprint;

            if (changed && !insideRange)
                return false;

            if (insideRange && workingData[i] != replacement[
                    i - ExpectedP006FileOffset])
                return false;
        }

        // The terminator after the field must remain NUL.
        return workingData[
            ExpectedP006FileOffset + ExpectedP006Footprint] == 0x00;
    }

    // Requirement 11: a modified original byte causes rejection with
    // no changes applied.
    bool testModifiedP006OriginalRejected()
    {
        FixtureEnvironment environment;

        if (!environment.initialize())
            return false;

        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();
        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        // Corrupt one planted original byte in the image.
        environment.data[ExpectedP006FileOffset + 9] ^= 0xFF;

        std::vector<uint8_t> workingData = environment.data;
        const std::vector<uint8_t> pristine = environment.data;

        std::vector<PatchOperation> operations;
        operations.push_back(entry->operation);

        std::vector<AppliedPatch> appliedPatches;
        size_t failedOperationIndex = static_cast<size_t>(-1);
        PatchPlanError planError = PatchPlanError::None;
        PatchTargetError targetError = PatchTargetError::None;

        const bool applied = applyPatchPlan(
            workingData,
            environment.image,
            operations,
            appliedPatches,
            failedOperationIndex,
            planError,
            targetError);

        return !applied &&
            planError == PatchPlanError::PatchTargetRejected &&
            targetError == PatchTargetError::OriginalBytesMismatch &&
            failedOperationIndex == 0 &&
            workingData == pristine &&
            appliedPatches.empty();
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

    // Requirement 12 (existing output never overwritten) is covered by
    // the patch pipeline suite and the patcher CLI suite against the
    // production executable.

    const bool results[] =
    {
        runTest("P006 present in production catalog", testP006PresentInCatalog),
        runTest("Catalog evidence matches operations", testCatalogEvidenceMatchesOperations),
        runTest("P006 original bytes exact", testP006OriginalBytesExact),
        runTest("P006 replacement bytes exact", testP006ReplacementBytesExact),
        runTest("P006 single trailing backslash", testP006SingleTrailingBackslash),
        runTest("P006 lengths identical", testP006LengthsIdentical),
        runTest("Termination and padding convention", testTerminationAndPaddingConvention),
        runTest("P004 entry unchanged", testP004EntryUnchanged),
        runTest("P006 resolves to expected file offset", testP006ResolvesToExpectedFileOffset),
        runTest("P006 application changes only target range", testP006ApplicationChangesOnlyTargetRange),
        runTest("Modified P006 original rejected", testModifiedP006OriginalRejected)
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

    std::cout << "ALL PATCH CATALOG TESTS PASSED\n";
    return 0;
}
