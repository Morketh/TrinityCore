#include "../patch_catalog.hpp"
#include "../patch_plan.hpp"
#include "../patch_target.hpp"
#include "pe_fixture.hpp"

#include <algorithm>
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

    const uint32_t ExpectedP007Rva = 0x212D450;
    const size_t ExpectedP007FileOffset = 0x212C250;
    const size_t ExpectedP007Footprint = 39;

    const uint32_t ExpectedP008Rva = 0x212D480;
    const size_t ExpectedP008FileOffset = 0x212C280;
    const size_t ExpectedP008Footprint = 35;

    // Documentation-only hostname for unit tests. Real deployment server
    // addresses are supplied at runtime through --server and are never
    // committed to this repository.
    const char TestCdnServer[] = "cdn.example.test";

    struct ExpectedCdnOperation
    {
        const char* patchId;
        uint32_t rva;
        size_t fileOffset;
        size_t footprint;
        const char* original;
        const char* replacement;
    };

    const ExpectedCdnOperation ExpectedCdnOperations[] =
    {
        {
            "P007",
            ExpectedP007Rva,
            ExpectedP007FileOffset,
            ExpectedP007Footprint,
            "http://WOW-CDN.FSTORM.EU/versions/35662",
            "http://cdn.example.test/versions/35662"
        },
        {
            "P008",
            ExpectedP008Rva,
            ExpectedP008FileOffset,
            ExpectedP008Footprint,
            "http://WOW-CDN.FSTORM.EU/cdns/35662",
            "http://cdn.example.test/cdns/35662"
        }
    };

    std::vector<uint8_t> toBytes(const char* text)
    {
        const std::string value(text);
        return std::vector<uint8_t>(value.begin(), value.end());
    }

    std::vector<uint8_t> paddedBytes(const char* text, size_t footprint)
    {
        std::vector<uint8_t> bytes = toBytes(text);
        bytes.resize(footprint, 0x00);
        return bytes;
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
            verifiedPatchCatalogEntries(TestCdnServer);

        const CatalogEntry* entry = findEntry(entries, "P006");

        if (entry == nullptr)
            return false;

        // P004 must remain present and ordered first.
        if (entries.size() != 4)
            return false;

        if (entries[0].operation.patchId != "P004")
            return false;

        return entries[1].operation.patchId == "P006";
    }

    // Requirement 2: catalog evidence matches the catalog operations.
    bool testCatalogEvidenceMatchesOperations()
    {
        const std::vector<PatchOperation> operations =
            verifiedPatchCatalog(TestCdnServer);
        const std::vector<PatchEvidence> evidence =
            verifiedPatchEvidenceCatalog(TestCdnServer);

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
            verifiedPatchCatalogEntries(TestCdnServer);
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
            verifiedPatchCatalogEntries(TestCdnServer);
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
            verifiedPatchCatalogEntries(TestCdnServer);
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
            verifiedPatchCatalogEntries(TestCdnServer);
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
            verifiedPatchCatalogEntries(TestCdnServer);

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
            verifiedPatchCatalogEntries(TestCdnServer);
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
            verifiedPatchCatalogEntries(TestCdnServer);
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
            verifiedPatchCatalogEntries(TestCdnServer);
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
            verifiedPatchCatalogEntries(TestCdnServer);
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

    bool testCdnEntriesHaveExactVerifiedBytes()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries(TestCdnServer);

        for (size_t i = 0; i < 2; ++i)
        {
            const ExpectedCdnOperation& expected =
                ExpectedCdnOperations[i];
            const CatalogEntry* entry =
                findEntry(entries, expected.patchId);

            if (entry == nullptr)
                return false;

            if (entry->operation.rva != expected.rva ||
                entry->evidence.rva != expected.rva ||
                entry->evidence.patchId != expected.patchId)
                return false;

            const std::vector<uint8_t> expectedOriginal =
                toBytes(expected.original);
            const std::vector<uint8_t> expectedReplacement =
                paddedBytes(expected.replacement, expected.footprint);

            if (expectedOriginal.size() != expected.footprint ||
                expectedReplacement.size() != expected.footprint)
                return false;

            if (entry->operation.expectedOriginal != expectedOriginal ||
                entry->operation.replacement != expectedReplacement ||
                entry->evidence.originalBytes != expectedOriginal ||
                entry->evidence.replacementBytes != expectedReplacement)
                return false;

            // The URL occupies a prefix; the remainder is NUL padding up to
            // the untouched on-disk terminator.
            const size_t urlLength =
                std::string(expected.replacement).size();

            for (size_t j = 0; j < expectedReplacement.size(); ++j)
            {
                if (j < urlLength)
                {
                    if (expectedReplacement[j] == 0x00)
                        return false;
                }
                else if (expectedReplacement[j] != 0x00)
                {
                    return false;
                }
            }
        }

        // Independent targets must not overlap each other or the existing
        // P004/P006 ranges.
        const ExpectedCdnOperation& versions = ExpectedCdnOperations[0];
        const ExpectedCdnOperation& cdns = ExpectedCdnOperations[1];

        if (versions.fileOffset + versions.footprint > cdns.fileOffset)
            return false;

        if (cdns.fileOffset < versions.fileOffset + versions.footprint)
            return false;

        return cdns.fileOffset + cdns.footprint <= ExpectedP004FileOffset;
    }

    bool testCdnServerValidationAndUrlConstruction()
    {
        std::string error;

        if (cdnServerMaxLength() != 17)
            return false;

        if (!validateCdnServer(TestCdnServer, error) || !error.empty())
            return false;

        if (!validateCdnServer("cdn.example:8080", error))
            return false;

        // 17-character authority fits the longer versions URL exactly;
        // an 18th character must be rejected by the derived limit.
        if (!validateCdnServer("cdn.example.tests", error))
            return false;

        error.clear();

        if (validateCdnServer("cdn.example.testsx", error) ||
            error.find("/versions/35662") == std::string::npos)
            return false;

        if (normalizedCdnServerEndpoint(TestCdnServer) !=
                "cdn.example.test:80" ||
            normalizedCdnServerEndpoint("cdn.example:8080") !=
                "cdn.example:8080")
            return false;

        const std::vector<uint8_t> maximumVersions =
            makeP007ReplacementBytes("cdn.example.tests");
        const std::vector<uint8_t> maximumCdns =
            makeP008ReplacementBytes("cdn.example.tests");

        if (maximumVersions.size() != ExpectedP007Footprint ||
            maximumCdns.size() != ExpectedP008Footprint ||
            maximumVersions.back() == 0x00 ||
            maximumCdns.back() == 0x00)
            return false;

        // 17 characters including an explicit port must also fit exactly.
        if (!validateCdnServer("cdn.example.co:80", error))
            return false;

        const std::vector<uint8_t> portMaximumVersions =
            makeP007ReplacementBytes("cdn.example.co:80");
        const std::vector<uint8_t> portMaximumCdns =
            makeP008ReplacementBytes("cdn.example.co:80");

        if (portMaximumVersions.size() != ExpectedP007Footprint ||
            portMaximumCdns.size() != ExpectedP008Footprint ||
            portMaximumVersions.back() == 0x00 ||
            portMaximumCdns.back() == 0x00)
            return false;

        const std::vector<uint8_t> versions =
            makeP007ReplacementBytes(TestCdnServer);
        const std::vector<uint8_t> cdns =
            makeP008ReplacementBytes(TestCdnServer);

        if (versions.size() != ExpectedP007Footprint ||
            cdns.size() != ExpectedP008Footprint)
            return false;

        const std::vector<uint8_t> versionsText =
            toBytes("http://cdn.example.test/versions/35662");
        const std::vector<uint8_t> cdnsText =
            toBytes("http://cdn.example.test/cdns/35662");

        if (!std::equal(
                versionsText.begin(), versionsText.end(),
                versions.begin()) ||
            !std::equal(cdnsText.begin(), cdnsText.end(), cdns.begin()))
            return false;

        for (size_t i = versionsText.size(); i < versions.size(); ++i)
        {
            if (versions[i] != 0x00)
                return false;
        }

        for (size_t i = cdnsText.size(); i < cdns.size(); ++i)
        {
            if (cdns[i] != 0x00)
                return false;
        }

        const std::vector<uint8_t> portVersions =
            makeP007ReplacementBytes("cdn.example:8080");
        const std::vector<uint8_t> portVersionsText =
            toBytes("http://cdn.example:8080/versions/35662");

        if (portVersions.size() != ExpectedP007Footprint ||
            !std::equal(
                portVersionsText.begin(), portVersionsText.end(),
                portVersions.begin()))
            return false;

        const char* const invalidServers[] =
        {
            "",
            "http://cdn.example.test",
            "cdn.example.test/path",
            "cdn.example.test:",
            "cdn:0",
            "cdn:70000",
            "cdn:abc",
            "cdn_example",
            "-cdn.example",
            ".cdn.example",
            "this-authority-is-too-long",
            "cdn.example.testsx"
        };

        for (size_t i = 0;
            i < sizeof(invalidServers) / sizeof(invalidServers[0]); ++i)
        {
            error.clear();

            if (validateCdnServer(invalidServers[i], error) ||
                error.empty())
                return false;

            if (!makeP007ReplacementBytes(invalidServers[i]).empty() ||
                !makeP008ReplacementBytes(invalidServers[i]).empty())
                return false;
        }

        return true;
    }

    struct CdnFixtureEnvironment
    {
        std::vector<uint8_t> data;
        PeImage image;

        static bool plant(
            std::vector<uint8_t>& destination,
            size_t offset,
            const char* text)
        {
            const std::vector<uint8_t> bytes = toBytes(text);

            if (destination.size() < offset + bytes.size() + 1)
                return false;

            std::memcpy(
                destination.data() + offset, bytes.data(), bytes.size());
            destination[offset + bytes.size()] = 0x00;
            return true;
        }

        bool initialize()
        {
            data = bfa_client_builder::tests::makeBfa35662Fixture();

            for (size_t i = 0; i < 2; ++i)
            {
                if (!plant(
                        data,
                        ExpectedCdnOperations[i].fileOffset,
                        ExpectedCdnOperations[i].original))
                    return false;
            }

            // Plant the actual post-terminator residue observed around
            // these strings. Applying either operation must not touch it.
            if (!plant(data, 0x212C278, "ons") ||
                !plant(data, 0x212C2A4, "dns") ||
                !plant(data, 0x212C2A8, "wow"))
                return false;

            // Unrelated logon and stock CDN data must remain unchanged.
            if (!plant(data, 0x2130E80,
                    ".legion.logon.firestorm-servers.com") ||
                !plant(data, 0x236B150,
                    "http://${region}.depot.battle.net:1119/${hash}.${usage}") ||
                !plant(data, 0x236B188,
                    "http://${region}.depot.battlenet.com.cn:1119/${hash}.${usage}"))
                return false;

            PeParseError parseError = PeParseError::None;
            return parsePeImage(data, image, parseError);
        }
    };

    bool testCdnOperationsApplyIndependentlyAndPreserveNeighbors()
    {
        CdnFixtureEnvironment environment;

        if (!environment.initialize())
            return false;

        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries(TestCdnServer);

        for (size_t i = 0; i < 2; ++i)
        {
            const ExpectedCdnOperation& expected =
                ExpectedCdnOperations[i];
            const CatalogEntry* entry =
                findEntry(entries, expected.patchId);

            if (entry == nullptr)
                return false;

            // Validate RVA -> file-offset resolution against the
            // production-accurate section table.
            size_t resolvedOffset = 0;
            PatchTargetError targetError = PatchTargetError::None;

            if (!validatePatchTarget(
                    environment.data,
                    environment.image,
                    entry->operation.rva,
                    entry->operation.expectedOriginal,
                    entry->operation.replacement,
                    resolvedOffset,
                    targetError))
                return false;

            if (resolvedOffset != expected.fileOffset)
                return false;

            std::vector<uint8_t> workingData = environment.data;
            const std::vector<uint8_t> pristine = environment.data;
            std::vector<PatchOperation> operations;
            operations.push_back(entry->operation);
            std::vector<AppliedPatch> appliedPatches;
            size_t failedOperationIndex = static_cast<size_t>(-1);
            PatchPlanError planError = PatchPlanError::None;
            targetError = PatchTargetError::None;

            if (!applyPatchPlan(
                    workingData,
                    environment.image,
                    operations,
                    appliedPatches,
                    failedOperationIndex,
                    planError,
                    targetError))
                return false;

            if (appliedPatches.size() != 1 ||
                appliedPatches[0].fileOffset != expected.fileOffset ||
                appliedPatches[0].rva != expected.rva)
                return false;

            const std::vector<uint8_t> replacement =
                paddedBytes(expected.replacement, expected.footprint);

            // Full-image containment check, not merely a field check:
            // only this operation's range may differ. This also proves
            // the other endpoint, terminators, residue, logon suffix,
            // and depot templates all retain their original bytes.
            for (size_t j = 0; j < workingData.size(); ++j)
            {
                const bool insideRange =
                    j >= expected.fileOffset &&
                    j < expected.fileOffset + expected.footprint;

                if (insideRange)
                {
                    if (workingData[j] !=
                        replacement[j - expected.fileOffset])
                        return false;
                }
                else if (workingData[j] != pristine[j])
                {
                    return false;
                }
            }

            if (workingData[expected.fileOffset + expected.footprint] != 0)
                return false;
        }

        return true;
    }

    bool testModifiedCdnOriginalsAreRejected()
    {
        CdnFixtureEnvironment environment;

        if (!environment.initialize())
            return false;

        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries(TestCdnServer);

        for (size_t i = 0; i < 2; ++i)
        {
            const ExpectedCdnOperation& expected =
                ExpectedCdnOperations[i];
            const CatalogEntry* entry =
                findEntry(entries, expected.patchId);

            if (entry == nullptr)
                return false;

            CdnFixtureEnvironment rejectedEnvironment;
            rejectedEnvironment = environment;
            rejectedEnvironment.data[
                expected.fileOffset + expected.footprint / 2] ^= 0xFF;

            std::vector<uint8_t> workingData = rejectedEnvironment.data;
            const std::vector<uint8_t> pristine = workingData;
            std::vector<PatchOperation> operations;
            operations.push_back(entry->operation);
            std::vector<AppliedPatch> appliedPatches;
            size_t failedOperationIndex = static_cast<size_t>(-1);
            PatchPlanError planError = PatchPlanError::None;
            PatchTargetError targetError = PatchTargetError::None;

            const bool applied = applyPatchPlan(
                workingData,
                rejectedEnvironment.image,
                operations,
                appliedPatches,
                failedOperationIndex,
                planError,
                targetError);

            if (applied ||
                planError != PatchPlanError::PatchTargetRejected ||
                targetError != PatchTargetError::OriginalBytesMismatch ||
                failedOperationIndex != 0 ||
                workingData != pristine ||
                !appliedPatches.empty())
                return false;
        }

        return true;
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
        runTest("Modified P006 original rejected", testModifiedP006OriginalRejected),
        runTest("P007/P008 exact verified bytes and independent ranges", testCdnEntriesHaveExactVerifiedBytes),
        runTest("Runtime server validation and CDN URL construction", testCdnServerValidationAndUrlConstruction),
        runTest("P007/P008 apply independently and preserve neighbors", testCdnOperationsApplyIndependentlyAndPreserveNeighbors),
        runTest("Modified P007/P008 originals rejected", testModifiedCdnOriginalsAreRejected)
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
