#pragma once

#include "cdn_types.hpp"
#include "cli.hpp"
#include "progress.hpp"

#include <ostream>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    struct AssetSummary
    {
        size_t metadataFilesPlanned;
        size_t metadataFilesCompleted;
        size_t archiveCountTotal;
        size_t archiveCountPlanned;
        size_t archiveCountCompleted;
        size_t patchArchiveCountTotal;
        size_t patchArchiveCountPlanned;
        size_t patchArchiveCountCompleted;
        unsigned long long metadataBytesExpected;
        unsigned long long archiveIndexBytesExpected;
        unsigned long long archiveBytesEstimated;

        AssetSummary()
            : metadataFilesPlanned(0),
              metadataFilesCompleted(0),
              archiveCountTotal(0),
              archiveCountPlanned(0),
              archiveCountCompleted(0),
              patchArchiveCountTotal(0),
              patchArchiveCountPlanned(0),
              patchArchiveCountCompleted(0),
              metadataBytesExpected(0),
              archiveIndexBytesExpected(0),
              archiveBytesEstimated(0)
        {
        }
    };

    struct SessionResult
    {
        // Executable identity.
        long long exeSize;
        std::string exeSha256;

        // Discovery evidence.
        DiscoveredEndpoints endpoints;

        // Resolved NGDP chain.
        VersionsRow versions;
        CdnsRow cdns;
        std::string buildConfigHash;
        std::string cdnConfigHash;
        BuildConfigInfo buildConfig;
        CdnConfigInfo cdnConfig;

        // Per-file outcomes.
        std::vector<ManifestFileEntry> files;
        AssetSummary summary;
        std::vector<std::string> warnings;
        std::vector<std::string> unresolved;

        bool discoverySucceeded;
        bool metadataChainResolved;
        bool requiredFailure;
        std::string completion;
        int exitCode;

        SessionResult()
            : exeSize(-1),
              discoverySucceeded(false),
              metadataChainResolved(false),
              requiredFailure(false),
              exitCode(1)
        {
        }
    };

    // Runs the full session: discovery, metadata chain resolution,
    // reporting, optional asset downloads with integrity
    // verification, and manifest generation. Always writes the
    // manifest (recording whatever was achieved) unless the output
    // directory itself could not be created.
    bool runDownloadSession(
        const CliOptions& options,
        SessionResult& resultOut,
        std::ostream& log,
        ProgressReporter* progress = nullptr);

    // Renders the machine-readable build/download manifest.
    std::string renderManifestJson(
        const CliOptions& options,
        const SessionResult& result,
        const std::string& timestampUtc);

    // UTC timestamp in ISO-8601 form (exposed for tests).
    std::string currentUtcTimestamp();
}
