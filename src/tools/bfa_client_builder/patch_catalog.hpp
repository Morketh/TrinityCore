#pragma once

#include "patch_evidence.hpp"
#include "patch_plan.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#define BFA_PATCH_CATALOG_API_VERSION 2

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

    // -----------------------------------------------------------------
    // P007 - NGDP versions discovery endpoint
    // P008 - NGDP cdns discovery endpoint
    //
    // Both strings occur exactly once in the prepared input, in .rdata.
    // The replacement authority is supplied at runtime via --server and
    // is NOT stored in this repository. The generated URLs must fit the
    // fixed original footprints; shorter URLs are NUL-padded, and the
    // on-disk terminators plus following residue bytes are untouched.
    // -----------------------------------------------------------------

    static const char P007_ORIGINAL_URL[] =
        "http://WOW-CDN.FSTORM.EU/versions/35662";

    static const size_t P007_FOOTPRINT = 39;
    static const uint32_t P007_RVA = 0x212D450;

    static const char P008_ORIGINAL_URL[] =
        "http://WOW-CDN.FSTORM.EU/cdns/35662";

    static const size_t P008_FOOTPRINT = 35;
    static const uint32_t P008_RVA = 0x212D480;

    static_assert(
        sizeof(P007_ORIGINAL_URL) - 1 == P007_FOOTPRINT,
        "P007 original URL length must equal the verified footprint");

    static_assert(
        sizeof(P008_ORIGINAL_URL) - 1 == P008_FOOTPRINT,
        "P008 original URL length must equal the verified footprint");

    // Maximum authority length derived from the longer generated URL.
    // Longest immutable parts: http:// (7) + /versions/35662 (15) = 22,
    // so 39 - 22 = 17. The cdns URL is shorter (18 fixed bytes) and
    // constrains nothing further. The validator and URL builder both use
    // these same constants, so host, optional port, and path are accounted
    // for together rather than validating the hostname alone.
    static const char CDN_URL_SCHEME[] = "http://";
    static const char P007_URL_PATH[] = "/versions/35662";
    static const char P008_URL_PATH[] = "/cdns/35662";

    inline size_t cdnServerMaxLength()
    {
        const size_t versionsFixed =
            sizeof(CDN_URL_SCHEME) - 1 + sizeof(P007_URL_PATH) - 1;
        const size_t cdnsFixed =
            sizeof(CDN_URL_SCHEME) - 1 + sizeof(P008_URL_PATH) - 1;

        size_t limit = P007_FOOTPRINT - versionsFixed;
        const size_t cdnsLimit = P008_FOOTPRINT - cdnsFixed;

        if (cdnsLimit < limit)
            limit = cdnsLimit;

        return limit;
    }

    // Canonical effective endpoint recorded in the manifest: hostname or
    // IPv4 literal plus the port actually used, with port 80 made explicit
    // when the operator omitted it. The patched URLs remain shorter when
    // the port is implicit, but the manifest still describes the endpoint
    // unambiguously.
    inline std::string normalizedCdnServerEndpoint(
        const std::string& server)
    {
        const size_t colon = server.find(':');

        if (colon == std::string::npos)
            return server + ":80";

        const std::string host = server.substr(0, colon);
        unsigned long port = 0;

        for (size_t i = colon + 1; i < server.size(); ++i)
        {
            port = port * 10 +
                static_cast<unsigned long>(server[i] - '0');
        }

        return host + ":" + std::to_string(port);
    }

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

    // Validate the operator-supplied CDN authority. The value is a
    // hostname or IPv4 literal with an optional :port, and must fit the
    // fixed URL footprints. It is never persisted by this repository.
    inline bool validateCdnServer(
        const std::string& server,
        std::string& errorOut)
    {
        errorOut.clear();

        if (server.empty())
        {
            errorOut = "--server must not be empty";
            return false;
        }

        if (server.size() > cdnServerMaxLength())
        {
            errorOut =
                "--server is too long: http:// plus the authority plus "
                "/versions/35662 must fit its fixed 39-byte footprint "
                "(the longer of the two discovery URLs), so the authority "
                "may be at most " +
                std::to_string(cdnServerMaxLength()) + " characters";
            return false;
        }

        if (server.front() == '.' || server.front() == '-' ||
            server.back() == '.' || server.back() == '-')
        {
            errorOut =
                "--server must not start or end with '.' or '-'";
            return false;
        }

        bool hasPort = false;
        size_t hostEnd = server.size();

        for (size_t i = 0; i < server.size(); ++i)
        {
            const unsigned char character =
                static_cast<unsigned char>(server[i]);

            if (character == ':')
            {
                if (hasPort || i == 0 || i + 1 == server.size())
                {
                    errorOut =
                        "--server must be host or host:port with a "
                        "single non-empty port";
                    return false;
                }

                hasPort = true;
                hostEnd = i;
                continue;
            }

            if (std::isalnum(character) == 0 &&
                character != '.' && character != '-')
            {
                errorOut =
                    "--server may contain only letters, digits, '.', "
                    "'-', and an optional ':port'";
                return false;
            }
        }

        if (hostEnd == 0)
        {
            errorOut = "--server is missing a host";
            return false;
        }

        if (hasPort)
        {
            unsigned long port = 0;

            for (size_t i = hostEnd + 1; i < server.size(); ++i)
            {
                const unsigned char character =
                    static_cast<unsigned char>(server[i]);

                if (std::isdigit(character) == 0)
                {
                    errorOut = "--server port must contain only digits";
                    return false;
                }

                port = port * 10 +
                    static_cast<unsigned long>(character - '0');

                if (port > 65535)
                {
                    errorOut = "--server port must be between 1 and 65535";
                    return false;
                }
            }

            if (port == 0)
            {
                errorOut = "--server port must be between 1 and 65535";
                return false;
            }
        }

        return true;
    }

    inline std::vector<uint8_t> makeCdnReplacementBytes(
        const std::string& server,
        const char* pathAndBuild,
        size_t footprint)
    {
        std::string error;

        if (!validateCdnServer(server, error))
            return std::vector<uint8_t>();

        const std::string text =
            std::string(CDN_URL_SCHEME) + server + pathAndBuild;

        if (text.size() > footprint)
            return std::vector<uint8_t>();

        std::vector<uint8_t> bytes(text.begin(), text.end());
        bytes.resize(footprint, 0x00);
        return bytes;
    }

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

    inline std::vector<uint8_t> makeP007OriginalBytes()
    {
        const std::string text(P007_ORIGINAL_URL);
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    inline std::vector<uint8_t> makeP007ReplacementBytes(
        const std::string& server)
    {
        return makeCdnReplacementBytes(
            server, P007_URL_PATH, P007_FOOTPRINT);
    }

    inline std::vector<uint8_t> makeP008OriginalBytes()
    {
        const std::string text(P008_ORIGINAL_URL);
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    inline std::vector<uint8_t> makeP008ReplacementBytes(
        const std::string& server)
    {
        return makeCdnReplacementBytes(
            server, P008_URL_PATH, P008_FOOTPRINT);
    }

    // Enabled entries only. Each entry pairs the operation with the
    // evidence record so the two lists can never drift apart.
    inline std::vector<CatalogEntry> verifiedPatchCatalogEntries(
        const std::string& cdnServer)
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

        const std::vector<uint8_t> versionsOriginalBytes =
            makeP007OriginalBytes();
        const std::vector<uint8_t> versionsReplacementBytes =
            makeP007ReplacementBytes(cdnServer);

        PatchEvidence versionsEvidence;
        versionsEvidence.patchId = "P007";
        versionsEvidence.rva = P007_RVA;
        versionsEvidence.originalBytes = versionsOriginalBytes;
        versionsEvidence.replacementBytes = versionsReplacementBytes;
        versionsEvidence.source =
            "Static PE byte and section analysis of the prepared input, "
            "plus wow-login-investigation.pcap first-startup evidence; "
            "replacement authority is supplied by the operator at runtime";
        versionsEvidence.observation =
            "Unique 39-byte versions URL at file offset 0x212C250 "
            "(.rdata, RVA 0x212D450) with its NUL terminator intact. "
            "Capture shows GET /versions/35662 on the Firestorm host. "
            "The runtime server URL is NUL-padded to the same 39-byte "
            "footprint, so the complete address is changed without "
            "relocation and following residue bytes are untouched. "
            "Runtime redirection additionally requires self-hosted TSV "
            "responses whose content hosts point to our infrastructure";

        entries.push_back(
            CatalogEntry(
                PatchOperation(
                    P007_RVA,
                    versionsOriginalBytes,
                    versionsReplacementBytes,
                    "P007",
                    "Redirect NGDP versions discovery to configured CDN"),
                versionsEvidence));

        const std::vector<uint8_t> cdnsOriginalBytes =
            makeP008OriginalBytes();
        const std::vector<uint8_t> cdnsReplacementBytes =
            makeP008ReplacementBytes(cdnServer);

        PatchEvidence cdnsEvidence;
        cdnsEvidence.patchId = "P008";
        cdnsEvidence.rva = P008_RVA;
        cdnsEvidence.originalBytes = cdnsOriginalBytes;
        cdnsEvidence.replacementBytes = cdnsReplacementBytes;
        cdnsEvidence.source =
            "Static PE byte and section analysis of the prepared input, "
            "plus wow-login-investigation.pcap first-startup evidence; "
            "replacement authority is supplied by the operator at runtime";
        cdnsEvidence.observation =
            "Unique 35-byte cdns URL at file offset 0x212C280 "
            "(.rdata, RVA 0x212D480) with its NUL terminator intact. "
            "Capture shows GET /cdns/35662 on the Firestorm host. "
            "The runtime server URL is NUL-padded to the same 35-byte "
            "footprint, so the complete address is changed without "
            "relocation and following residue bytes are untouched. "
            "Runtime redirection additionally requires self-hosted TSV "
            "responses whose content hosts point to our infrastructure";

        entries.push_back(
            CatalogEntry(
                PatchOperation(
                    P008_RVA,
                    cdnsOriginalBytes,
                    cdnsReplacementBytes,
                    "P008",
                    "Redirect NGDP CDN discovery to configured CDN"),
                cdnsEvidence));

        return entries;
    }

    inline std::vector<PatchOperation> verifiedPatchCatalog(
        const std::string& cdnServer)
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries(cdnServer);

        std::vector<PatchOperation> operations;
        operations.reserve(entries.size());

        for (size_t i = 0; i < entries.size(); ++i)
            operations.push_back(entries[i].operation);

        return operations;
    }

    inline std::vector<PatchEvidence> verifiedPatchEvidenceCatalog(
        const std::string& cdnServer)
    {
        const std::vector<CatalogEntry> entries =
            verifiedPatchCatalogEntries(cdnServer);

        std::vector<PatchEvidence> evidence;
        evidence.reserve(entries.size());

        for (size_t i = 0; i < entries.size(); ++i)
            evidence.push_back(entries[i].evidence);

        return evidence;
    }
}
