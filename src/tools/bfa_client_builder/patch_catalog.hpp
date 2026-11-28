#pragma once

#include "patch_evidence.hpp"
#include "patch_plan.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    // Production patch catalog for BFA 8.3.7 / build 35662.
    //
    // Rules enforced by this file:
    //   - Every enabled operation ships with a matching evidence record.
    //   - Original bytes were extracted from the actual prepared
    //     executable (SHA-256 8177403a8708fe643478cf16f5e053fe
    //     969363eadb68a7243f77751fe725bcf9, 45,646,824 bytes) and
    //     occur exactly once in the image.
    //   - Replacement footprints never exceed the original footprint;
    //     shorter replacements are NUL-padded in place.
    //
    // Disabled candidates (do NOT enable without fresh verification):
    //   P001 Portal hostname ........... `.actual.battle.net\0` signature
    //                                    absent from the prepared input.
    //   P002 World RSA modulus ......... candidate sites 0x223C5F0 /
    //                                    0x22F0E60; original modulus bytes
    //                                    unknown, not verified.
    //   P003 Versions endpoint ......... legacy endpoint absent;
    //                                    Firestorm candidates unverified.
    //   P005 Certificate signing modulus trailer identified; original
    //                                    modulus bytes unknown.

    // -----------------------------------------------------------------
    // P004 - Certificate fingerprint URL redirect
    //
    // File offset 0x2372408 (.rdata), RVA 0x2373608.
    // Original: unique NUL-terminated URL, 59 bytes before the
    // terminator, followed by NUL padding.
    // Replacement: 50-byte localhost URL padded with 9 NUL bytes to
    // the identical 59-byte footprint; the string terminator at
    // index 59 is untouched.
    // -----------------------------------------------------------------

    static const char P004_ORIGINAL_URL[] =
        "http://nydus.battle.net/Bnet/zxx/client/bgs-key-fingerprint";

    static const char P004_REPLACEMENT_URL[] =
        "http://127.0.0.1:1/Bnet/client/bgs-key-fingerprint";

    static const size_t P004_FOOTPRINT = 59;
    static const uint32_t P004_RVA = 0x2373608;

    static_assert(
        sizeof(P004_ORIGINAL_URL) - 1 == P004_FOOTPRINT,
        "P004 original URL length must equal the verified footprint");

    static_assert(
        sizeof(P004_REPLACEMENT_URL) - 1 <= P004_FOOTPRINT,
        "P004 replacement URL must fit the original footprint");

    // -----------------------------------------------------------------
    // P006 - Launcher registry key namespace
    //
    // File offset 0x22DD008 (.rdata), RVA 0x22DE208.
    // Original: unique NUL-terminated registry key prefix, exactly
    // 58 bytes before the terminator; one occurrence in the image.
    // Replacement: exactly 58 bytes with a single trailing backslash,
    // filling the identical footprint with no padding; the string
    // terminator at index 58 is untouched.
    // -----------------------------------------------------------------

    static const char P006_ORIGINAL_KEY[] =
        "Software\\Blizzard Entertainment\\Battle.net\\Launch Options\\";

    static const char P006_REPLACEMENT_KEY[] =
        "Software\\AscEmu Server Emulator\\Battle.net\\Launch Options\\";

    static const size_t P006_FOOTPRINT = 58;
    static const uint32_t P006_RVA = 0x22DE208;

    static_assert(
        sizeof(P006_ORIGINAL_KEY) - 1 == P006_FOOTPRINT,
        "P006 original key length must equal the verified footprint");

    static_assert(
        sizeof(P006_REPLACEMENT_KEY) - 1 == P006_FOOTPRINT,
        "P006 replacement key length must equal the original footprint");

    struct CatalogEntry
    {
        PatchOperation operation;
        PatchEvidence evidence;

        CatalogEntry(
            const PatchOperation& catalogOperation,
            const PatchEvidence& catalogEvidence)
            : operation(catalogOperation),
              evidence(catalogEvidence)
        {
        }
    };

    inline std::vector<uint8_t> makeP004OriginalBytes()
    {
        const std::string text(P004_ORIGINAL_URL);
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    inline std::vector<uint8_t> makeP004ReplacementBytes()
    {
        const std::string text(P004_REPLACEMENT_URL);
        std::vector<uint8_t> bytes(text.begin(), text.end());
        bytes.resize(P004_FOOTPRINT, 0x00);
        return bytes;
    }

    inline std::vector<uint8_t> makeP006OriginalBytes()
    {
        const std::string text(P006_ORIGINAL_KEY);
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    inline std::vector<uint8_t> makeP006ReplacementBytes()
    {
        // Exactly 58 bytes with a single trailing backslash; fills the
        // footprint completely, so no NUL padding is appended here. The
        // on-disk terminator at index 58 remains untouched.
        const std::string text(P006_REPLACEMENT_KEY);
        std::vector<uint8_t> bytes(text.begin(), text.end());
        bytes.resize(P006_FOOTPRINT, 0x00);
        return bytes;
    }

    // Enabled entries only. Each entry pairs the operation with the
    // evidence record so the two lists can never drift apart.
    inline std::vector<CatalogEntry> verifiedPatchCatalogEntries()
    {
        std::vector<CatalogEntry> entries;

        const std::vector<uint8_t> originalBytes =
            makeP004OriginalBytes();
        const std::vector<uint8_t> replacementBytes =
            makeP004ReplacementBytes();

        PatchEvidence evidence;
        evidence.patchId = "P004";
        evidence.rva = P004_RVA;
        evidence.originalBytes = originalBytes;
        evidence.replacementBytes = replacementBytes;
        evidence.source =
            "Byte scan of prepared input /home/admiral/bfa35662-Wow.exe "
            "(SHA-256 8177403a8708fe643478cf16f5e053fe"
            "969363eadb68a7243f77751fe725bcf9, 45646824 bytes)";
        evidence.observation =
            "Unique NUL-terminated URL at file offset 0x2372408 "
            "(.rdata, RVA 0x2373608), one occurrence in the image, "
            "followed by NUL padding; 50-byte localhost replacement "
            "NUL-padded to the identical 59-byte footprint";

        entries.push_back(
            CatalogEntry(
                PatchOperation(
                    P004_RVA,
                    originalBytes,
                    replacementBytes,
                    "P004",
                    "Redirect certificate fingerprint URL to a closed "
                    "local port"),
                evidence));

        const std::vector<uint8_t> keyOriginalBytes =
            makeP006OriginalBytes();
        const std::vector<uint8_t> keyReplacementBytes =
            makeP006ReplacementBytes();

        PatchEvidence keyEvidence;
        keyEvidence.patchId = "P006";
        keyEvidence.rva = P006_RVA;
        keyEvidence.originalBytes = keyOriginalBytes;
        keyEvidence.replacementBytes = keyReplacementBytes;
        keyEvidence.source =
            "Byte scan of prepared input /home/admiral/bfa35662-Wow.exe "
            "(SHA-256 8177403a8708fe643478cf16f5e053fe"
            "969363eadb68a7243f77751fe725bcf9, 45646824 bytes)";
        keyEvidence.observation =
            "Unique NUL-terminated registry key prefix at file offset "
            "0x22DD008 (.rdata, RVA 0x22DE208), one occurrence in the "
            "image, exactly 58 bytes before the terminator; approved "
            "AscEmu replacement is exactly 58 bytes with a single "
            "trailing backslash, filling the identical footprint with "
            "the terminator untouched";

        entries.push_back(
            CatalogEntry(
                PatchOperation(
                    P006_RVA,
                    keyOriginalBytes,
                    keyReplacementBytes,
                    "P006",
                    "Move launcher registry key to the AscEmu namespace"),
                keyEvidence));

        return entries;
    }

    inline std::vector<PatchOperation> verifiedPatchCatalog()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();

        std::vector<PatchOperation> operations;
        operations.reserve(entries.size());

        for (size_t i = 0; i < entries.size(); ++i)
            operations.push_back(entries[i].operation);

        return operations;
    }

    inline std::vector<PatchEvidence> verifiedPatchEvidenceCatalog()
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries();

        std::vector<PatchEvidence> evidence;
        evidence.reserve(entries.size());

        for (size_t i = 0; i < entries.size(); ++i)
            evidence.push_back(entries[i].evidence);

        return evidence;
    }
}
