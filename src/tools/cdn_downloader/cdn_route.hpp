#pragma once

#include <cstdint>
#include <string>

namespace cdn_downloader
{
    // Route shape of one CDN: where configuration objects and data objects
    // live relative to a base URL. The path component comes from the cdns
    // table (for example "tpr/wow"); nothing here is vendor specific, and the
    // legacy BFA prefixes are expressible without a special case in the
    // callers.
    struct CdnRoute
    {
        std::string configPrefix;  // e.g. "tpr/wow/config"
        std::string objectPrefix;  // e.g. "tpr/wow/data"
        std::string patchPrefix;   // e.g. "tpr/wow/data"
        std::string indexSuffix;   // e.g. ".index"

        CdnRoute();

        // Standard TACT layout for a cdns "Path" value.
        static CdnRoute forPath(const std::string& path);

        // Layout used by the BFA Firestorm deployment: objects under
        // /cdn/data, patch objects under /patch, metadata under /data.
        static CdnRoute legacyBfa();

        // Returns false with an actionable message when a prefix is empty,
        // carries a scheme or a leading slash, or when the suffix is not
        // dot-prefixed.
        bool validate(std::string& errorOut) const;

        std::string configUrl(
            const std::string& baseUrl,
            const std::string& hashHex) const;

        std::string objectUrl(
            const std::string& baseUrl,
            const std::string& hashHex,
            bool patch,
            bool index) const;
    };

    // "abcdef.." -> "ab/cd/abcdef.."
    std::string hexPairPath(const std::string& hashHex);

    // Joins a base URL and a relative path with exactly one slash.
    std::string joinUrl(
        const std::string& baseUrl,
        const std::string& relativePath);
}
