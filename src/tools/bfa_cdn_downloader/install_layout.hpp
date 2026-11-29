#pragma once

#include "cdn_types.hpp"
#include "cli.hpp"
#include "download_session.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    // One object placed into the client Data installation. The
    // acquisition manifest records where the object came from; this
    // structure records where it was installed and what validation
    // accompanied it.
    struct InstallFileEntry
    {
        std::string objectClass;
        std::string logicalName;
        std::string sourceRelative;
        std::string installRelative;
        std::string status;
        std::string verification;
        long long bytes;
        std::string detail;

        InstallFileEntry()
            : bytes(-1)
        {
        }
    };

    struct InstallResult
    {
        bool enabled;
        std::string rootDirectory;
        std::string state;
        bool metadataComplete;
        bool looseIndexesComplete;
        bool archiveIndexesComplete;
        bool dataArchivesComplete;
        bool patchArchivesComplete;
        size_t metadataInstalled;
        size_t looseIndexesInstalled;
        size_t archiveIndexesInstalled;
        size_t dataArchivesInstalled;
        size_t patchArchivesInstalled;
        size_t importedSeedFiles;
        unsigned long long installedBytes;
        std::vector<InstallFileEntry> files;
        std::string error;

        InstallResult()
            : enabled(false),
              metadataComplete(false),
              looseIndexesComplete(false),
              archiveIndexesComplete(false),
              dataArchivesComplete(false),
              patchArchivesComplete(false),
              metadataInstalled(0),
              looseIndexesInstalled(0),
              archiveIndexesInstalled(0),
              dataArchivesInstalled(0),
              patchArchivesInstalled(0),
              importedSeedFiles(0),
              installedBytes(0)
        {
        }
    };

    // Materializes a client Data tree from the already-acquired staging
    // tree. The staging tree is never modified. Existing files in the
    // install tree are reused only when their size matches; replacements
    // are written to a temporary path and renamed into place.
    bool materializeInstallation(
        const CliOptions& options,
        const SessionResult& result,
        InstallResult& installOut,
        std::string& errorOut);

    // Renders the installation manifest. This is written next to the
    // installation tree, not over the acquisition manifest.
    std::string renderInstallationManifest(
        const CliOptions& options,
        const SessionResult& result,
        const InstallResult& install,
        const std::string& timestampUtc);
}
