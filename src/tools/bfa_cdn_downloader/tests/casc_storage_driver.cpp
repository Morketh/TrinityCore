// Test driver for the local CASC storage writer.
//
// materializeCascStorage() normally runs inside a download session. This
// driver exercises it against a prepared staging tree so the writer can
// be tested without a live CDN:
//
//   casc_storage_driver <staging> <storage> <archiveHash[,hash...]>
//                       <buildKey> <cdnKey> [encodingKey] [rootKey]
//
// It is a development helper, not part of the production binary.

#include "../casc_storage.hpp"
#include "../cli.hpp"
#include "../download_session.hpp"
#include "../file_backend.hpp"
#include "../ngdp_parse.hpp"

#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    std::vector<std::string> splitComma(const std::string& text)
    {
        std::vector<std::string> parts;
        std::string current;

        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == ',')
            {
                parts.push_back(current);
                current.clear();
                continue;
            }

            current.push_back(text[i]);
        }

        if (!current.empty())
            parts.push_back(current);

        return parts;
    }
}

int main(int argc, char** argv)
{
    using namespace bfa_cdn_downloader;

    if (argc < 6)
    {
        std::cerr << "usage: " << argv[0]
                  << " <staging> <storage> <archiveHash[,hash...]>"
                     " <buildKey> <cdnKey> [encodingKey] [rootKey]\n";
        return 2;
    }

    bool synthetic = false;
    bool reconstruct = false;
    std::vector<char*> positional;

    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--synthetic") == 0)
        {
            synthetic = true;
            continue;
        }

        if (std::strcmp(argv[i], "--reconstruct") == 0)
        {
            reconstruct = true;
            continue;
        }

        positional.push_back(argv[i]);
    }

    if (positional.size() < 5)
    {
        std::cerr << "usage: " << argv[0]
                  << " [--synthetic] <staging> <storage>"
                     " <archiveHash[,hash...]> <buildKey> <cdnKey>\n";
        return 2;
    }

    CliOptions options;
    options.outputDirectory = positional[0];
    options.workspaceDirectory = positional[0];
    options.cascStorageDirectory = positional[1];
    options.cascSyntheticMetadata = synthetic;
    options.cascReconstructArchiveHeaders = reconstruct;

    SessionResult result;
    result.discoverySucceeded = true;
    result.metadataChainResolved = true;
    result.buildConfig.valid = true;
    result.cdnConfig.valid = true;
    result.buildConfigHash = positional[3];
    result.cdnConfigHash = positional[4];
    result.versions.versionsName = "test-build";
    result.versions.buildId = "0";
    result.cdns.path = "tpr/test";
    result.cdnConfig.archives = splitComma(positional[2]);

    if (positional.size() > 5)
        result.buildConfig.encoding = positional[5];

    if (positional.size() > 6)
        result.buildConfig.root = positional[6];

    if (synthetic || reconstruct)
    {
        const std::string buildConfigPath = joinPath(
            options.outputDirectory,
            "cdn/config/" + result.buildConfigHash.substr(0, 2) + "/" +
                result.buildConfigHash.substr(2, 2) + "/" +
                result.buildConfigHash);
        std::vector<uint8_t> rawConfig;
        std::string configError;

        if (!readFileWhole(buildConfigPath, rawConfig, configError))
        {
            std::cerr << "build config: " << configError << "\n";
            return 1;
        }

        const std::string text(rawConfig.begin(), rawConfig.end());
        KeyValueConfig parsed;

        if (!parseKeyValueConfig(text, parsed, configError) ||
            !parseBuildConfig(parsed, result.buildConfig, configError))
        {
            std::cerr << "build config parse: " << configError << "\n";
            return 1;
        }

        const char* roles[] =
            { "build-config", "cdn-config", "encoding", "root",
              "install", "download", "size" };

        for (size_t i = 0; i < 7; ++i)
        {
            ManifestFileEntry file;
            file.logicalName = roles[i];
            file.status = FileStatus::Downloaded;

            std::string ckey;

            if (i == 0)
                ckey = result.buildConfigHash;
            else if (i == 1)
                ckey = result.cdnConfigHash;
            else if (i == 2)
                ckey = result.buildConfig.encoding;
            else if (i == 3)
                ckey = result.buildConfig.root;
            else if (i == 4 && !result.buildConfig.install.empty())
                ckey = result.buildConfig.install[0];
            else if (i == 5 && !result.buildConfig.download.empty())
                ckey = result.buildConfig.download[0];
            else if (i == 6 && !result.buildConfig.size.empty())
                ckey = result.buildConfig.size[0];

            if (ckey.empty())
                continue;

            file.ckey = ckey;
            file.relativeOutputPath =
                "cdn/config/" + ckey.substr(0, 2) + "/" +
                ckey.substr(2, 2) + "/" + ckey;
            result.files.push_back(file);
        }
    }

    CascStorageResult storage;
    std::string error;

    const bool ok = materializeCascStorage(
        options, result, storage, error);

    std::cout << "state=" << storage.state << '\n';
    std::cout << "records_considered=" << storage.recordsConsidered << '\n';
    std::cout << "records_planned=" << storage.recordsPlanned << '\n';
    std::cout << "records_written=" << storage.recordsWritten << '\n';
    std::cout << "records_skipped_unusable="
              << storage.recordsSkippedUnusable << '\n';
    std::cout << "exact_duplicates=" << storage.exactDuplicates << '\n';
    std::cout << "archives_written=" << storage.archivesWritten << '\n';
    std::cout << "index_files=" << storage.indexFilesWritten << '\n';
    std::cout << "populated_buckets=" << storage.populatedBuckets << '\n';
    std::cout << "empty_buckets=" << storage.emptyBuckets << '\n';
    std::cout << "metadata_complete="
              << (storage.metadataComplete ? "true" : "false") << '\n';

    for (size_t i = 0; i < storage.warnings.size() && i < 10; ++i)
        std::cout << "warning=" << storage.warnings[i] << '\n';

    if (ok && (synthetic || reconstruct))
    {
        const std::string manifestPath = joinPath(
            options.cascStorageDirectory, "storage-manifest.json");
        const std::string json = renderCascStorageManifest(
            options, result, storage, currentUtcTimestamp());
        std::vector<uint8_t> bytes(json.begin(), json.end());
        std::string manifestError;

        if (!makeParentDirectories(manifestPath, manifestError) ||
            !writeFileWhole(manifestPath, bytes, manifestError))
        {
            std::cerr << "manifest: " << manifestError << "\n";
            return 1;
        }
    }

    for (size_t i = 0; i < storage.warnings.size(); ++i)
        std::cout << "warning=" << storage.warnings[i] << '\n';

    if (!ok)
    {
        std::cerr << "error=" << error << '\n';
        return 1;
    }

    return 0;
}
