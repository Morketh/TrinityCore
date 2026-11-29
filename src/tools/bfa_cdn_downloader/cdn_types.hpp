#pragma once

// Shared data types for the BFA CDN downloader.
//
// This tool is fully independent of the bfa_client_builder patching
// pipeline: no patch application, no shared build targets, no runtime
// dependency between the tools. The only conceptual overlap is that
// both read the same client executable - each implements its own
// minimal reading logic.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    // Result of scanning the client executable for CDN endpoints.
    struct DiscoveredEndpoints
    {
        bool found;
        std::string versionsUrl;
        std::string cdnsUrl;
        std::string cdnRoot;
        std::string buildId;
        bool legacyDepotTemplateFound;
        size_t versionsUrlFileOffset;
        size_t cdnsUrlFileOffset;

        DiscoveredEndpoints()
            : found(false),
              legacyDepotTemplateFound(false),
              versionsUrlFileOffset(0),
              cdnsUrlFileOffset(0)
        {
        }
    };

    // One row of the NGDP versions TSV.
    struct VersionsRow
    {
        std::string region;
        std::string buildConfig;
        std::string cdnConfig;
        std::string keyRing;
        std::string buildId;
        std::string versionsName;
        std::string productConfig;
    };

    // One row of the NGDP cdns TSV.
    struct CdnsRow
    {
        std::string region;
        std::string path;
        std::vector<std::string> hosts;
        std::vector<std::string> servers;
        std::string configPath;
    };

    // A parsed "# <Name> Configuration" style key = value file.
    // Values keep their multiplicity (space-separated in the file).
    struct KeyValueConfig
    {
        std::vector<std::string> keys;
        std::vector<std::vector<std::string> > values;

        bool has(const std::string& key) const;
        // Returns the first value, or empty string when absent.
        std::string first(const std::string& key) const;
        // Returns all values, or an empty vector when absent.
        std::vector<std::string> all(const std::string& key) const;
    };

    // Typed view over the build configuration.
    struct BuildConfigInfo
    {
        bool valid;
        std::string root;
        std::string rootSize;
        std::string encoding;
        std::string encodingSize;
        std::vector<std::string> encodingKeys;
        std::vector<uint64_t> encodingKeySizes;
        std::vector<std::string> install;
        std::vector<std::string> installSizes;
        std::vector<std::string> download;
        std::vector<std::string> downloadSizes;
        std::vector<std::string> size;
        std::vector<std::string> sizeSizes;
        std::string buildName;
        std::string buildUid;
        std::string buildProduct;

        BuildConfigInfo()
            : valid(false)
        {
        }
    };

    // Typed view over the CDN configuration.
    struct CdnConfigInfo
    {
        bool valid;
        std::vector<std::string> archives;
        std::vector<uint64_t> archiveIndexSizes;
        std::vector<std::string> patchArchives;
        std::vector<uint64_t> patchArchiveIndexSizes;
        std::string fileIndex;
        uint64_t fileIndexSize;
        std::string patchFileIndex;
        uint64_t patchFileIndexSize;

        CdnConfigInfo()
            : valid(false),
              fileIndexSize(0),
              patchFileIndexSize(0)
        {
        }
    };

    // Verification result kinds recorded in the manifest.
    enum class VerificationLevel
    {
        None,           // no authoritative metadata available
        SizeOnly,       // exact size matched metadata
        ChecksumMd5,    // MD5(content) matched the authoritative name
        BlteFrames,     // every BLTE frame MD5 matched
        IndexStructure, // archive index footer + naming chain verified
        ArchiveFragments // every indexed fragment starts with BLTE magic
    };

    const char* verificationLevelName(VerificationLevel level);

    enum class FileStatus
    {
        DryRun,
        Downloaded,
        SkippedExisting,
        Partial,
        Failed
    };

    const char* fileStatusName(FileStatus status);

    struct ManifestAttempt
    {
        std::string url;
        std::string error;
        std::string contentRange;
        long status;
        unsigned long long bytesReceived;
        std::string verification;
        unsigned long long bytesRequested;
        std::string fragmentKey;
        unsigned long long archiveOffset;
        unsigned long long fragmentSize;
        std::string sourceIndex;

        ManifestAttempt()
            : status(0),
              bytesReceived(0),
              bytesRequested(0),
              archiveOffset(0),
              fragmentSize(0)
        {
        }
    };

    // One entry of the download manifest.
    struct ManifestFileEntry
    {
        std::string logicalName;
        std::string ckey;
        std::string ekey;
        std::string cdnUrl;
        std::string relativeOutputPath;
        long long expectedSize;
        long long actualSize;
        long long expectedEncodedSize;
        long long expectedDecodedSize;
        std::string expectedChecksum;
        std::string actualChecksum;
        VerificationLevel verification;
        FileStatus status;
        bool purgedFromCdn;
        bool required;
        std::vector<ManifestAttempt> attempts;
        std::string detail;

        ManifestFileEntry()
            : expectedSize(-1),
              actualSize(-1),
              expectedEncodedSize(-1),
              expectedDecodedSize(-1),
              verification(VerificationLevel::None),
              status(FileStatus::DryRun),
              purgedFromCdn(false),
              required(true)
        {
        }
    };
}
