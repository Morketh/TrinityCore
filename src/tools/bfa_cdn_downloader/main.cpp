#include "cli.hpp"
#include "../bfa_tools_banner.hpp"
#include "casc_storage.hpp"
#include "download_session.hpp"
#include "install_layout.hpp"
#include "progress.hpp"

#include <iostream>
#include <string>
#include <vector>

#include "file_backend.hpp"

namespace
{
    bool writeManifestFile(
        const std::string& outputDirectory,
        const bfa_cdn_downloader::CliOptions& options,
        const bfa_cdn_downloader::SessionResult& result,
        std::string& errorOut)
    {
        const std::string manifestPath =
            bfa_cdn_downloader::joinPath(
                outputDirectory, "manifest.json");

        const std::string content =
            bfa_cdn_downloader::renderManifestJson(
                options,
                result,
                bfa_cdn_downloader::currentUtcTimestamp());

        std::vector<uint8_t> bytes(content.begin(), content.end());

        if (!bfa_cdn_downloader::makeParentDirectories(
                manifestPath, errorOut))
            return false;

        return bfa_cdn_downloader::writeFileWhole(
            manifestPath, bytes, errorOut);
    }

    bool writeTextFile(
        const std::string& path,
        const std::string& text,
        std::string& errorOut)
    {
        std::vector<uint8_t> bytes(text.begin(), text.end());

        if (!bfa_cdn_downloader::makeParentDirectories(path, errorOut))
            return false;

        return bfa_cdn_downloader::writeFileWhole(path, bytes, errorOut);
    }
}

int main(int argc, char** argv)
{
    using namespace bfa_cdn_downloader;

    CliOptions options;
    std::string cliError;

    const CliParseResult parseResult =
        parseCliOptions(argc, argv, options, cliError);

    if (parseResult == CliParseResult::HelpRequested)
    {
        std::cout << cliUsageText(argv[0]);
        return 0;
    }

    if (parseResult == CliParseResult::Error)
    {
        std::cerr << "Argument error: " << cliError << "\n\n";
        std::cerr << cliUsageText(argv[0]);
        return 2;
    }

    if (!options.headless)
    {
        bfa_tools::showBanner(
            std::cout, "bfa_cdn_downloader",
            "BFA 8.3.7 build 35662 CDN acquisition and local CASC builder");
    }

    const OutputMode mode =
        options.headless ? OutputMode::Headless
        : (options.tui ? OutputMode::Tui : OutputMode::Plain);

    NullStreamBuffer nullBuffer;
    std::ostream nullStream(&nullBuffer);
    std::ostream& console =
        mode == OutputMode::Plain ? std::cout : nullStream;
    std::ostream& errors =
        mode == OutputMode::Plain ? std::cerr : nullStream;
    std::ostream& sessionLog =
        mode == OutputMode::Plain ? std::cout : nullStream;

    installTerminalRestoreHandlers();

    ProgressReporter progress(mode, std::cout);
    progress.start();

    SessionResult result;

    const bool sessionRan =
        runDownloadSession(options, result, sessionLog, &progress);

    InstallResult installResult;

    if (sessionRan && !options.installDirectory.empty())
    {
        std::string installError;

        if (!materializeInstallation(
                options, result, installResult, installError))
        {
            installResult.error = installError;
            const std::string failedManifest = joinPath(
                workspaceRoot(options), "install-manifest.json");
            const std::string failedJson = renderInstallationManifest(
                options, result, installResult,
                currentUtcTimestamp());
            std::vector<uint8_t> failedBytes(
                failedJson.begin(), failedJson.end());
            std::string failedManifestError;

            if (!makeParentDirectories(
                    failedManifest, failedManifestError) ||
                !writeFileWhole(
                    failedManifest, failedBytes,
                    failedManifestError))
            {
                errors << "Installation manifest: FAILED ("
                          << failedManifestError << ")\n";
            }

            errors << "Installation: FAILED (" << installError
                      << ")\n";
            result.exitCode = 1;
        }
        else
        {
            const std::string installManifest = joinPath(
                workspaceRoot(options), "install-manifest.json");
            const std::string installJson =
                renderInstallationManifest(
                    options, result, installResult,
                    currentUtcTimestamp());
            std::vector<uint8_t> installBytes(
                installJson.begin(), installJson.end());
            std::string installManifestError;

            if (!makeParentDirectories(
                    installManifest, installManifestError) ||
                !writeFileWhole(
                    installManifest, installBytes,
                    installManifestError))
            {
                errors << "Installation manifest: FAILED ("
                          << installManifestError << ")\n";
                result.exitCode = 1;
            }
            else
            {
                console << "Installation: "
                          << installResult.state << " ("
                          << installResult.metadataInstalled
                          << " metadata, "
                          << installResult.looseIndexesInstalled
                          << " loose indexes, "
                          << installResult.archiveIndexesInstalled
                          << " archive indexes, "
                          << installResult.dataArchivesInstalled
                          << " data payloads, "
                          << installResult.patchArchivesInstalled
                          << " patch payloads; seed files "
                          << installResult.importedSeedFiles << ")\n";
                console << "Install manifest: "
                          << installManifest << '\n';
            }
        }
    }

    CascStorageResult cascStorage;

    if (sessionRan && !options.cascStorageDirectory.empty())
    {
        std::string storageError;

        if (!materializeCascStorage(
                options, result, cascStorage, storageError))
        {
            cascStorage.error = storageError;

            const std::string storageManifest = joinPath(
                workspaceRoot(options), "storage-manifest.json");
            std::string manifestWriteError;

            if (!writeTextFile(
                    storageManifest,
                    renderCascStorageManifest(
                        options, result, cascStorage,
                        currentUtcTimestamp()),
                    manifestWriteError))
            {
                errors << "CASC storage manifest: FAILED ("
                          << manifestWriteError << ")\n";
            }

            errors << "CASC storage: FAILED (" << storageError
                      << ")\n";
            result.exitCode = 1;
        }
        else
        {
            const std::string storageManifest = joinPath(
                workspaceRoot(options), "storage-manifest.json");
            std::string manifestWriteError;

            if (!writeTextFile(
                    storageManifest,
                    renderCascStorageManifest(
                        options, result, cascStorage,
                        currentUtcTimestamp()),
                    manifestWriteError))
            {
                errors << "CASC storage manifest: FAILED ("
                          << manifestWriteError << ")\n";
                result.exitCode = 1;
            }
            else
            {
                console << "CASC storage: " << cascStorage.state
                          << " (" << cascStorage.recordsWritten
                          << " records, "
                          << cascStorage.archivesWritten
                          << " archives, "
                          << cascStorage.populatedBuckets
                          << " populated buckets, "
                          << cascStorage.emptyBuckets
                          << " empty buckets)\n";
                console << "CASC storage manifest: "
                          << storageManifest << '\n';
            }
        }
    }

    // Always attempt to persist what was achieved.
    if (result.discoverySucceeded || sessionRan)
    {
        std::string manifestError;

        if (!writeManifestFile(
                workspaceRoot(options), options, result,
                manifestError))
        {
            errors << "Manifest: FAILED (" << manifestError
                      << ")\n";
        }
        else
        {
            console << "Manifest: "
                      << joinPath(
                             workspaceRoot(options),
                             "manifest.json")
                      << '\n';
        }
    }

    progress.stop();

    // The TUI owned the screen until now. Print the classified failure
    // evidence into the scrollback so a failed run is never silent.
    if (mode == OutputMode::Tui)
    {
        const std::string lastError = progress.lastErrorText();

        if (!lastError.empty())
            std::cout << "Last error: " << lastError << "\n";

        if (result.requiredFailure)
            std::cout << "Session: FAILED\n";

        for (size_t i = 0; i < result.unresolved.size() && i < 5; ++i)
            std::cout << "  unresolved: " << result.unresolved[i] << "\n";

        for (size_t i = 0; i < result.warnings.size() && i < 5; ++i)
            std::cout << "  warning: " << result.warnings[i] << "\n";

        if (!result.completion.empty())
            std::cout << "Completion: " << result.completion << "\n";
    }

    if (!sessionRan)
    {
        std::cerr << "Session: FAILED before asset stage\n";
        return 1;
    }

    if (mode == OutputMode::Tui)
    {
        console << "Manifest: " << joinPath(
            workspaceRoot(options), "manifest.json") << '\n';

        if (!options.installDirectory.empty())
        {
            console << "Install manifest: " << joinPath(
                workspaceRoot(options), "install-manifest.json") << '\n';
        }

        if (!options.cascStorageDirectory.empty())
        {
            console << "CASC storage manifest: " << joinPath(
                workspaceRoot(options), "storage-manifest.json")
                << '\n';
        }
    }

    // Summary line.
    size_t failedFiles = 0;
    size_t downloadedFiles = 0;
    size_t skippedFiles = 0;

    for (size_t i = 0; i < result.files.size(); ++i)
    {
        if (result.files[i].status == FileStatus::Failed)
            ++failedFiles;

        if (result.files[i].status == FileStatus::Downloaded)
            ++downloadedFiles;

        if (result.files[i].status == FileStatus::SkippedExisting)
            ++skippedFiles;
    }

    console << "Summary: " << downloadedFiles << " downloaded, "
              << skippedFiles << " revalidated-existing, "
              << failedFiles << " failed\n";

    for (size_t i = 0; i < result.warnings.size(); ++i)
        console << "Warning: " << result.warnings[i] << '\n';

    for (size_t i = 0; i < result.unresolved.size(); ++i)
        console << "Unresolved: " << result.unresolved[i] << '\n';

    return result.exitCode;
}
