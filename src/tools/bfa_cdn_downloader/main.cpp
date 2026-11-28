#include "cli.hpp"
#include "download_session.hpp"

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

    SessionResult result;

    const bool sessionRan =
        runDownloadSession(options, result, std::cout);

    // Always attempt to persist what was achieved.
    if (result.discoverySucceeded || sessionRan)
    {
        std::string manifestError;

        if (!writeManifestFile(
                options.outputDirectory, options, result,
                manifestError))
        {
            std::cerr << "Manifest: FAILED (" << manifestError
                      << ")\n";
        }
        else
        {
            std::cout << "Manifest: "
                      << joinPath(
                             options.outputDirectory,
                             "manifest.json")
                      << '\n';
        }
    }

    if (!sessionRan)
    {
        std::cerr << "Session: FAILED before asset stage\n";
        return 1;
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

    std::cout << "Summary: " << downloadedFiles << " downloaded, "
              << skippedFiles << " revalidated-existing, "
              << failedFiles << " failed\n";

    for (size_t i = 0; i < result.warnings.size(); ++i)
        std::cout << "Warning: " << result.warnings[i] << '\n';

    for (size_t i = 0; i < result.unresolved.size(); ++i)
        std::cout << "Unresolved: " << result.unresolved[i] << '\n';

    return result.exitCode;
}
