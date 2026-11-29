#include "../cli.hpp"
#include "../download_session.hpp"
#include "../file_backend.hpp"
#include "../hash_utils.hpp"
#include "../install_layout.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

// Integration tests for the BFA CDN downloader against a controlled
// local fixture CDN (tests/fixture_server.py). No live Blizzard or
// Firestorm endpoints are contacted and no game processes are run.
//
// Usage: bfa_cdn_downloader_integration_tests <port> <fixture-dir> <work-dir>

using namespace bfa_cdn_downloader;

namespace
{
    size_t passedCount = 0;
    size_t failedCount = 0;

    void expect(bool condition, const std::string& name)
    {
        if (condition)
        {
            ++passedCount;
            std::cout << "[PASS] " << name << '\n';
            return;
        }

        ++failedCount;
        std::cout << "[FAIL] " << name << '\n';
    }

    std::map<std::string, std::string> loadFixtureInfo(
        const std::string& path)
    {
        std::map<std::string, std::string> values;
        std::ifstream input(path.c_str());
        std::string line;

        while (std::getline(input, line))
        {
            const size_t equals = line.find('=');

            if (equals == std::string::npos)
                continue;

            values[line.substr(0, equals)] =
                line.substr(equals + 1);
        }

        return values;
    }

    std::string makeSyntheticExe(
        const std::string& path,
        const std::string& port)
    {
        std::vector<uint8_t> image(8192, 0x90);

        const std::string versions =
            "http://127.0.0.1:" + port + "/versions/99999";
        const std::string cdns =
            "http://127.0.0.1:" + port + "/cdns/99999";

        std::memcpy(image.data() + 256, versions.c_str(),
            versions.size() + 1);
        std::memcpy(image.data() + 512, cdns.c_str(),
            cdns.size() + 1);

        std::string error;
        writeFileWhole(path, image, error);
        return path;
    }

    bool fileContains(
        const std::string& path,
        const std::string& needle)
    {
        std::vector<uint8_t> data;
        std::string error;

        if (!readFileWhole(path, data, error))
            return false;

        const std::string content(data.begin(), data.end());
        return content.find(needle) != std::string::npos;
    }

    const ManifestFileEntry* findFileEntry(
        const SessionResult& result,
        const std::string& logicalName)
    {
        for (size_t i = 0; i < result.files.size(); ++i)
        {
            if (result.files[i].logicalName == logicalName)
                return &result.files[i];
        }

        return nullptr;
    }

    size_t countStatus(
        const SessionResult& result,
        FileStatus status)
    {
        size_t count = 0;

        for (size_t i = 0; i < result.files.size(); ++i)
        {
            if (result.files[i].status == status)
                ++count;
        }

        return count;
    }

    bool noTempFilesLeft(const SessionResult& result,
        const std::string& outputDirectory)
    {
        for (size_t i = 0; i < result.files.size(); ++i)
        {
            if (result.files[i].relativeOutputPath.empty())
                continue;

            const std::string destination = joinPath(
                outputDirectory,
                result.files[i].relativeOutputPath);

            if (pathExists(temporaryPathFor(destination)))
                return false;
        }

        return true;
    }

    struct SessionRun
    {
        SessionResult result;
        std::string log;
        bool ran;
    };

    SessionRun runSession(
        const std::string& exePath,
        const std::string& outputDirectory,
        bool dryRun,
        ArchivePolicy archivePolicy,
        bool allowMissing = false,
        ArchivePolicy patchArchivePolicy = ArchivePolicy::None,
        size_t maxArchives = 0,
        size_t maxArchiveFragments = 0,
        const std::string& installDirectory = std::string(),
        const std::string& cascSeedDirectory = std::string(),
        size_t jobs = 1)
    {
        CliOptions options;
        options.exePath = exePath;
        options.outputDirectory = outputDirectory;
        options.region = "us";
        options.dryRun = dryRun;
        options.verbose = false;
        options.timeoutSeconds = 15;
        options.archivePolicy = archivePolicy;
        options.maxArchives = maxArchives;
        options.allowMissing = allowMissing;
        options.patchArchivePolicy = patchArchivePolicy;
        options.maxPatchArchives = 0;
        options.maxArchiveFragments = maxArchiveFragments;
        options.installDirectory = installDirectory.empty()
            ? outputDirectory
            : installDirectory;
        options.cascSeedDirectory = cascSeedDirectory;
        options.jobs = jobs;

        SessionRun run;
        std::ostringstream logStream;
        run.ran = runDownloadSession(options, run.result, logStream);
        run.log = logStream.str();

        // Mirror the CLI main(): persist the manifest for whatever
        // the session achieved.
        if (run.result.discoverySucceeded || run.ran)
        {
            std::string error;

            const std::string workspace = workspaceRoot(options);

            if (makeDirectoriesRecursive(workspace, error))
            {
                const std::string content = renderManifestJson(
                    options, run.result, currentUtcTimestamp());
                std::vector<uint8_t> bytes(
                    content.begin(), content.end());
                writeFileWhole(
                    joinPath(workspace, "manifest.json"),
                    bytes, error);
            }
        }

        if (run.ran && !options.installDirectory.empty())
        {
            InstallResult install;
            std::string error;
            const bool installed = materializeInstallation(
                options, run.result, install, error);

            if (!installed)
            {
                run.result.exitCode = 1;
                std::cout << "install failed: " << error << '\n';
            }
            else
            {
                const std::string content =
                    renderInstallationManifest(
                        options, run.result, install,
                        currentUtcTimestamp());
                std::vector<uint8_t> bytes(
                    content.begin(), content.end());
                writeFileWhole(
                    joinPath(
                        workspaceRoot(options),
                        "install-manifest.json"),
                    bytes, error);
            }
        }

        return run;
    }
}

int main(int argc, char** argv)
{
    if (argc != 4)
    {
        std::cerr << "Usage: " << argv[0]
                  << " <port> <fixture-dir> <work-dir>\n";
        return 2;
    }

    const std::string port(argv[1]);
    const std::string fixtureDirectory(argv[2]);
    const std::string workDirectory(argv[3]);

    const std::map<std::string, std::string> info =
        loadFixtureInfo(fixtureDirectory + "/generation_info.txt");

    if (info.find("build_config_hash") == info.end())
    {
        std::cerr << "generation_info.txt missing or incomplete\n";
        return 2;
    }

    const std::string exePath =
        makeSyntheticExe(workDirectory + "/fake-exe.bin", port);

    std::cout << "========== CDN DOWNLOADER INTEGRATION TESTS ==========\n";

    // ---------------------------------------------------------
    // Test 1: dry-run resolves the chain, downloads no assets.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/dry";
        const SessionRun run =
            runSession(exePath, output, true, ArchivePolicy::None);

        const SessionResult& result = run.result;

        const ManifestFileEntry* rootEntry =
            findFileEntry(result, "root");
        const ManifestFileEntry* encodingEntry =
            findFileEntry(result, "encoding");

        bool ok = run.ran &&
            result.exitCode == 0 &&
            result.discoverySucceeded &&
            result.metadataChainResolved &&
            result.versions.buildConfig ==
                info.at("build_config_hash") &&
            result.versions.cdnConfig ==
                info.at("cdn_config_hash") &&
            result.versions.buildId == "99999" &&
            result.buildConfig.buildName == "TEST-99999fixture" &&
            result.summary.metadataFilesPlanned == 5 &&
            result.summary.archiveCountTotal == 4 &&
            result.summary.patchArchiveCountTotal == 1 &&
            countStatus(result, FileStatus::Downloaded) == 0 &&
            rootEntry != nullptr &&
            rootEntry->status == FileStatus::DryRun &&
            encodingEntry != nullptr &&
            encodingEntry->status == FileStatus::DryRun &&
            pathExists(output + "/.acquisition/manifest.json") &&
            !pathExists(output + "/.acquisition/cdn/config/" +
                info.at("root_hash").substr(0, 2) + "/" +
                info.at("root_hash").substr(2, 2) + "/" +
                info.at("root_hash"));

        expect(ok, "Dry run resolves chain and downloads no assets");

        if (!ok)
            std::cout << run.log << '\n';
    }

    // ---------------------------------------------------------
    // Test 2: full metadata download with verification.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/full";
        const SessionRun run =
            runSession(exePath, output, false, ArchivePolicy::None);

        const SessionResult& result = run.result;

        const ManifestFileEntry* buildConfig =
            findFileEntry(result, "build-config");
        const ManifestFileEntry* cdnConfig =
            findFileEntry(result, "cdn-config");
        const ManifestFileEntry* encoding =
            findFileEntry(result, "encoding");
        const ManifestFileEntry* root =
            findFileEntry(result, "root");
        const ManifestFileEntry* sizeEntry =
            findFileEntry(result, "size");
        const ManifestFileEntry* fileIndex =
            findFileEntry(result, "file-index");
        const ManifestFileEntry* patchFileIndex =
            findFileEntry(result, "patch-file-index");

        bool sizeWarningFound = false;

        for (size_t i = 0; i < result.warnings.size(); ++i)
        {
            if (result.warnings[i].find("size") != std::string::npos &&
                result.warnings[i].find("purged") != std::string::npos)
            {
                sizeWarningFound = true;
            }
        }

        const std::string encodingRelative =
            "cdn/config/" +
            info.at("encoding_hash").substr(0, 2) + "/" +
            info.at("encoding_hash").substr(2, 2) + "/" +
            info.at("encoding_hash");

        bool ok = run.ran &&
            result.exitCode == 0 &&
            buildConfig != nullptr &&
            buildConfig->status == FileStatus::Downloaded &&
            buildConfig->verification ==
                VerificationLevel::ChecksumMd5 &&
            buildConfig->actualChecksum ==
                info.at("build_config_hash") &&
            cdnConfig != nullptr &&
            cdnConfig->status == FileStatus::Downloaded &&
            cdnConfig->actualChecksum ==
                info.at("cdn_config_hash") &&
            encoding != nullptr &&
            encoding->status == FileStatus::Downloaded &&
            encoding->verification ==
                VerificationLevel::BlteFrames &&
            encoding->actualSize ==
                strtoll(info.at("encoding_size").c_str(), nullptr, 10) &&
            root != nullptr &&
            root->status == FileStatus::Downloaded &&
            root->verification == VerificationLevel::BlteFrames &&
            sizeEntry != nullptr &&
            sizeEntry->status == FileStatus::Failed &&
            sizeEntry->purgedFromCdn &&
            sizeWarningFound &&
            fileIndex != nullptr &&
            fileIndex->status == FileStatus::Downloaded &&
            fileIndex->verification ==
                VerificationLevel::IndexStructure &&
            fileIndex->actualSize ==
                strtoll(info.at("file_index_size").c_str(),
                    nullptr, 10) &&
            patchFileIndex != nullptr &&
            patchFileIndex->status == FileStatus::Failed &&
            patchFileIndex->purgedFromCdn &&
            pathExists(output + "/.acquisition/" + encodingRelative) &&
            result.summary.metadataFilesCompleted == 4 &&
            noTempFilesLeft(result, output) &&
            fileContains(output + "/.acquisition/manifest.json",
                "\"status\": \"downloaded\"") &&
            fileContains(output + "/.acquisition/manifest.json",
                "\"verification\": \"blte-frames\"") &&
            fileContains(output + "/.acquisition/manifest.json",
                "\"purged_from_cdn\": true");

        expect(ok,
            "Metadata downloads verify sizes, MD5 names, and BLTE "
            "frames; purged objects warned not failed; loose "
            "file-index verified; manifest written");

        if (!ok)
            std::cout << run.log << '\n';
    }

    // ---------------------------------------------------------
    // Test 2b: client Data installation layout, separation, and
    // idempotent materialization.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/install-stage";
        const std::string install = workDirectory + "/client-data";
        const SessionRun run = runSession(
            exePath, output, false, ArchivePolicy::Limited,
            false, ArchivePolicy::All, 1, 0, install);

        const SessionResult& result = run.result;

        const ManifestFileEntry* dataArchive = nullptr;
        const ManifestFileEntry* patchArchive = nullptr;
        const ManifestFileEntry* dataIndex = nullptr;
        const ManifestFileEntry* patchIndex = nullptr;

        for (size_t i = 0; i < result.files.size(); ++i)
        {
            const ManifestFileEntry& file = result.files[i];

            if (file.logicalName.compare(0, 8, "archive-") == 0 &&
                file.logicalName.find("-index-") == std::string::npos &&
                file.status == FileStatus::Downloaded)
                dataArchive = &file;

            if (file.logicalName.compare(0, 14,
                    "patch-archive-") == 0 &&
                file.logicalName.find("-index-") == std::string::npos &&
                file.status == FileStatus::Downloaded)
                patchArchive = &file;

            if (file.logicalName.compare(0, 14,
                    "archive-index-") == 0 &&
                file.status == FileStatus::Downloaded)
                dataIndex = &file;

            if (file.logicalName.compare(0, 20,
                    "patch-archive-index-") == 0 &&
                file.status == FileStatus::Downloaded)
                patchIndex = &file;
        }

        const std::string buildConfigPath = install +
            "/Data/config/" +
            info.at("build_config_hash").substr(0, 2) + "/" +
            info.at("build_config_hash").substr(2, 2) + "/" +
            info.at("build_config_hash");

        bool ok = run.ran &&
            pathExists(install + "/.build.info") &&
            pathExists(buildConfigPath) &&
            pathExists(install + "/Data/indices/" +
                info.at("file_index_hash") + ".index") &&
            pathExists(install + "/Data/data") &&
            pathExists(install + "/Data/patch") &&
            pathExists(output + "/.acquisition/install-manifest.json") &&
            dataArchive != nullptr &&
            patchArchive != nullptr &&
            dataIndex != nullptr &&
            patchIndex != nullptr;

        std::string dataName;
        std::string patchName;

        if (dataArchive != nullptr)
        {
            dataName = dataArchive->ekey;
            ok = ok && !pathExists(
                install + "/Data/data/" + dataName) &&
                !pathExists(install + "/Data/patch/" + dataName);
        }

        if (patchArchive != nullptr)
        {
            patchName = patchArchive->ekey;
            ok = ok && !pathExists(
                install + "/Data/patch/" + patchName) &&
                !pathExists(install + "/Data/data/" + patchName);
        }

        if (dataIndex != nullptr)
        {
            ok = ok && pathExists(
                install + "/Data/indices/" + dataName +
                ".index");
        }

        if (patchIndex != nullptr)
        {
            ok = ok && pathExists(
                install + "/Data/indices/" + patchName +
                ".index");
        }

        ok = ok &&
            fileContains(output + "/.acquisition/install-manifest.json",
                "\"state\": \"partial\"") &&
            fileContains(output + "/.acquisition/install-manifest.json",
                "\"data_archives_complete\": true") &&
            fileContains(output + "/.acquisition/install-manifest.json",
                "\"patch_archives_complete\": true") &&
            !pathExists(install + "/Data/data/" + dataName + ".part") &&
            !pathExists(install + "/Data/patch/" + patchName + ".part");

        expect(ok,
            "Client installation creates .build.info, Data/config, "
            "Data/indices, Data/data and Data/patch with EKey names");

        if (!ok)
            std::cout << run.log << '\n';

        const SessionRun second = runSession(
            exePath, output, false, ArchivePolicy::Limited,
            false, ArchivePolicy::All, 1, 0, install);

        const bool secondOk = second.ran &&
            second.result.exitCode == 0 &&
            pathExists(install + "/.build.info") &&
            fileContains(output + "/.acquisition/install-manifest.json",
                "\"status\": \"reused\"") &&
            fileContains(output + "/.acquisition/install-manifest.json",
                "\"state\": \"partial\"");

        expect(secondOk,
            "Repeated installation is idempotent and reuses files");

        if (!secondOk)
            std::cout << second.log << '\n';
    }

    // ---------------------------------------------------------
    // Test 3: rerun revalidates and skips existing files.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/full";
        const SessionRun run =
            runSession(exePath, output, false, ArchivePolicy::None);

        const SessionResult& result = run.result;

        bool ok = run.ran &&
            result.exitCode == 0 &&
            countStatus(result, FileStatus::SkippedExisting) >= 7 &&
            countStatus(result, FileStatus::Downloaded) == 0 &&
            countStatus(result, FileStatus::Failed) == 2 &&
            findFileEntry(result, "size") != nullptr &&
            findFileEntry(result, "size")->purgedFromCdn &&
            findFileEntry(result, "patch-file-index") != nullptr &&
            findFileEntry(result, "patch-file-index")->purgedFromCdn;

        expect(ok,
            "Second run revalidates existing files and skips them; "
            "purged metadata stays a soft warning");

        if (!ok)
            std::cout << run.log << '\n';
    }

    // ---------------------------------------------------------
    // Test 4: corrupted existing file is re-downloaded.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/full";
        const std::string encodingPath = output + "/.acquisition/cdn/config/" +
            info.at("encoding_hash").substr(0, 2) + "/" +
            info.at("encoding_hash").substr(2, 2) + "/" +
            info.at("encoding_hash");

        std::vector<uint8_t> content;
        std::string error;
        bool corrupted = false;

        if (readFileWhole(encodingPath, content, error) &&
            !content.empty())
        {
            content[content.size() - 1] ^= 0xFF;
            corrupted =
                writeFileWhole(encodingPath, content, error);
        }

        const SessionRun run =
            runSession(exePath, output, false, ArchivePolicy::None);

        const ManifestFileEntry* encoding =
            findFileEntry(run.result, "encoding");

        bool ok = corrupted && run.ran &&
            run.result.exitCode == 0 &&
            encoding != nullptr &&
            encoding->status == FileStatus::Downloaded &&
            encoding->verification ==
                VerificationLevel::BlteFrames;

        expect(ok,
            "Corrupted existing file fails revalidation and is "
            "re-downloaded");

        if (!ok)
            std::cout << run.log << '\n';
    }

    // ---------------------------------------------------------
    // Test 5: archives - healthy archive verifies end-to-end;
    // fake-empty-200 and truncated responses fail safely with no
    // partial publication and no temp leftovers.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/arch";
        const SessionRun run =
            runSession(exePath, output, false, ArchivePolicy::All);

        const SessionResult& result = run.result;

        const std::string archiveName = info.at("archive_name");
        const std::string archiveRelative =
            "cdn/data/" + archiveName.substr(0, 2) + "/" +
            archiveName.substr(2, 2) + "/" + archiveName;

        const ManifestFileEntry* archiveEntry =
            findFileEntry(result, "archive-" + archiveName);
        const ManifestFileEntry* indexEntry =
            findFileEntry(result, "archive-index-" + archiveName);
        const ManifestFileEntry* emptyIndex =
            findFileEntry(result,
                "archive-index-" + info.at("empty_archive_name"));
        const ManifestFileEntry* truncIndex =
            findFileEntry(result,
                "archive-index-" + info.at("trunc_archive_name"));
        const ManifestFileEntry* purgedIndex =
            findFileEntry(result,
                "archive-index-" + info.at("purged_archive_name"));

        bool ok = run.ran &&
            result.exitCode == 1 &&
            indexEntry != nullptr &&
            indexEntry->status == FileStatus::Downloaded &&
            indexEntry->verification ==
                VerificationLevel::IndexStructure &&
            archiveEntry != nullptr &&
            archiveEntry->status == FileStatus::Downloaded &&
            archiveEntry->verification ==
                VerificationLevel::ArchiveFragments &&
            archiveEntry->actualSize ==
                strtoll(info.at("archive_size").c_str(), nullptr, 10) &&
            pathExists(output + "/.acquisition/" + archiveRelative) &&
            emptyIndex != nullptr &&
            emptyIndex->status == FileStatus::Failed &&
            truncIndex != nullptr &&
            truncIndex->status == FileStatus::Failed &&
            purgedIndex != nullptr &&
            purgedIndex->status == FileStatus::Failed &&
            purgedIndex->purgedFromCdn &&
            noTempFilesLeft(result, output) &&
            fileContains(output + "/.acquisition/manifest.json",
                "\"status\": \"failed\"");

        expect(ok,
            "Healthy archive verifies (index structure + fragment "
            "magics); empty-200 and truncated responses fail safely");

        if (!ok)
            std::cout << run.log << '\n';

        // The failed archive data files must not exist at all.
        const std::string emptyArchivePath = output + "/.acquisition/cdn/data/" +
            info.at("empty_archive_name").substr(0, 2) + "/" +
            info.at("empty_archive_name").substr(2, 2) + "/" +
            info.at("empty_archive_name");
        const std::string truncArchivePath = output + "/.acquisition/cdn/data/" +
            info.at("trunc_archive_name").substr(0, 2) + "/" +
            info.at("trunc_archive_name").substr(2, 2) + "/" +
            info.at("trunc_archive_name");

        expect(!pathExists(emptyArchivePath) &&
            !pathExists(truncArchivePath),
            "No partial or unverified archive data published");
    }

    // ---------------------------------------------------------
    // Test 5b: bounded fragment acquisition is partial, leaves a
    // resumable work file, and a repeated run skips verified data.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/arch_limit";
        const std::string archiveName = info.at("archive_name");
        const std::string archiveRelative =
            "cdn/data/" + archiveName.substr(0, 2) + "/" +
            archiveName.substr(2, 2) + "/" + archiveName;
        const SessionRun first = runSession(
            exePath, output, false, ArchivePolicy::Limited,
            false, ArchivePolicy::None, 1, 1);
        const ManifestFileEntry* firstEntry =
            findFileEntry(first.result,
                "archive-" + archiveName);
        const SessionRun second = runSession(
            exePath, output, false, ArchivePolicy::Limited,
            false, ArchivePolicy::None, 1, 1);
        const ManifestFileEntry* secondEntry =
            findFileEntry(second.result,
                "archive-" + archiveName);

        bool firstAttemptIsRange = false;
        if (firstEntry != nullptr && !firstEntry->attempts.empty())
        {
            for (size_t i = 0;
                i < firstEntry->attempts.size(); ++i)
            {
                if (firstEntry->attempts[i].status == 206 &&
                    !firstEntry->attempts[i].contentRange.empty() &&
                    firstEntry->attempts[i].bytesRequested > 0 &&
                    firstEntry->attempts[i].bytesReceived ==
                        firstEntry->attempts[i].bytesRequested)
                {
                    firstAttemptIsRange = true;
                }
            }
        }

        const std::string partPath =
            output + "/.acquisition/" + archiveRelative + ".part";
        std::vector<uint8_t> partBytes;
        std::string partError;
        bool corruptSameSize = false;
        bool truncatedPart = false;

        if (readFileWhole(partPath, partBytes, partError) &&
            partBytes.size() > 2)
        {
            const size_t originalSize = partBytes.size();
            partBytes[1] ^= 0xFF;
            corruptSameSize =
                writeFileWhole(partPath, partBytes, partError) &&
                partBytes.size() == originalSize;
        }

        const SessionRun third = runSession(
            exePath, output, false, ArchivePolicy::Limited,
            false, ArchivePolicy::None, 1, 1);
        const ManifestFileEntry* thirdEntry =
            findFileEntry(third.result,
                "archive-" + archiveName);
        bool thirdReacquired = false;
        bool thirdRejected = false;
        if (thirdEntry != nullptr)
        {
            for (size_t i = 0; i < thirdEntry->attempts.size(); ++i)
            {
                if (thirdEntry->attempts[i].status == 206 &&
                    thirdEntry->attempts[i].bytesReceived ==
                        thirdEntry->attempts[i].bytesRequested)
                    thirdReacquired = true;
                if (thirdEntry->attempts[i].verification ==
                    "existing-fragment-rejected")
                    thirdRejected = true;
            }
        }

        if (readFileWhole(partPath, partBytes, partError) &&
            partBytes.size() > 2)
        {
            partBytes.resize(partBytes.size() / 2);
            truncatedPart =
                writeFileWhole(partPath, partBytes, partError);
        }

        const SessionRun fourth = runSession(
            exePath, output, false, ArchivePolicy::Limited,
            false, ArchivePolicy::None, 1, 1);
        const ManifestFileEntry* fourthEntry =
            findFileEntry(fourth.result,
                "archive-" + archiveName);
        bool fourthReacquired = false;
        bool fourthRejected = false;
        if (fourthEntry != nullptr)
        {
            for (size_t i = 0; i < fourthEntry->attempts.size(); ++i)
            {
                if (fourthEntry->attempts[i].status == 206 &&
                    fourthEntry->attempts[i].bytesReceived ==
                        fourthEntry->attempts[i].bytesRequested)
                    fourthReacquired = true;
                if (fourthEntry->attempts[i].verification ==
                    "existing-fragment-rejected")
                    fourthRejected = true;
            }
        }

        bool secondIsExisting = false;
        if (secondEntry != nullptr)
        {
            for (size_t i = 0;
                i < secondEntry->attempts.size(); ++i)
            {
                if (secondEntry->attempts[i].verification ==
                    "existing-fragment")
                    secondIsExisting = true;
            }
        }

        const bool ok = first.ran && second.ran &&
            first.result.exitCode == 0 &&
            first.result.completion == "partial" &&
            firstEntry != nullptr &&
            firstEntry->status == FileStatus::Partial &&
            firstAttemptIsRange &&
            pathExists(output + "/.acquisition/" + archiveRelative + ".part") &&
            !pathExists(output + "/.acquisition/" + archiveRelative) &&
            second.result.exitCode == 0 &&
            second.result.completion == "partial" &&
            secondEntry != nullptr &&
            secondEntry->status == FileStatus::Partial &&
            secondIsExisting &&
            corruptSameSize && truncatedPart &&
            third.ran && fourth.ran &&
            thirdEntry != nullptr &&
            fourthEntry != nullptr &&
            thirdEntry->status == FileStatus::Partial &&
            fourthEntry->status == FileStatus::Partial &&
            thirdReacquired && fourthReacquired &&
            thirdRejected && fourthRejected;

        expect(ok,
            "Bounded archive fragments are range-verified, partial, "
            "resumable, and idempotent");

        if (!ok)
        {
            std::cout << first.log << '\n' << second.log << '\n'
                << third.log << '\n' << fourth.log << '\n';
        }
    }

    // ---------------------------------------------------------
    // Test 5c: a corrupt existing patch fragment is rejected by
    // its indexed MD5 and reacquired.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/arch_patch_limit";
        const std::string patchName = info.at("patch_archive_name");
        const std::string patchRelative =
            "cdn/data/" + patchName.substr(0, 2) + "/" +
            patchName.substr(2, 2) + "/" + patchName;
        const SessionRun first = runSession(
            exePath, output, false, ArchivePolicy::None,
            false, ArchivePolicy::All, 0, 1);
        const std::string partPath =
            output + "/.acquisition/" + patchRelative + ".part";

        std::vector<uint8_t> partBytes;
        std::string partError;
        bool corruptSameSize = false;

        if (readFileWhole(partPath, partBytes, partError) &&
            partBytes.size() > 2)
        {
            const size_t originalSize = partBytes.size();
            partBytes[1] ^= 0xFF;
            corruptSameSize =
                writeFileWhole(partPath, partBytes, partError) &&
                partBytes.size() == originalSize;
        }

        const SessionRun second = runSession(
            exePath, output, false, ArchivePolicy::None,
            false, ArchivePolicy::All, 0, 1);
        const ManifestFileEntry* entry =
            findFileEntry(second.result,
                "patch-archive-" + patchName);
        bool reacquired = false;
        bool rejected = false;
        if (entry != nullptr)
        {
            for (size_t i = 0; i < entry->attempts.size(); ++i)
            {
                if (entry->attempts[i].status == 206 &&
                    entry->attempts[i].bytesReceived ==
                        entry->attempts[i].bytesRequested)
                    reacquired = true;
                if (entry->attempts[i].verification ==
                    "existing-fragment-rejected")
                    rejected = true;
            }
        }

        const bool ok = first.ran && second.ran && corruptSameSize &&
            first.result.exitCode == 0 &&
            second.result.exitCode == 0 &&
            entry != nullptr &&
            entry->status == FileStatus::Partial &&
            reacquired && rejected &&
            !pathExists(output + "/.acquisition/" + patchRelative);

        expect(ok,
            "Corrupt existing patch fragment is rejected and "
            "reacquired");

        if (!ok)
        {
            std::cout << first.log << '\n' << second.log << '\n';
        }
    }

    // ---------------------------------------------------------
    // Test 6: session against an executable without endpoints
    // fails during discovery without any network access.
    // ---------------------------------------------------------
    {
        const std::string badExe = workDirectory + "/bad-exe.bin";
        std::vector<uint8_t> noise(4096, 0x2A);
        std::string error;
        writeFileWhole(badExe, noise, error);

        const SessionRun run =
            runSession(badExe, workDirectory + "/never", false,
                ArchivePolicy::None);

        expect(!run.ran && !run.result.discoverySucceeded &&
            !pathExists(workDirectory + "/never/manifest.json"),
            "Executable without CDN endpoints fails discovery");
    }

    // ---------------------------------------------------------
    // Test 7: --allow-missing softens only 404-purged objects;
    // fake-empty-200 and truncated responses stay hard failures.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/arch-missing";
        const SessionRun run = runSession(
            exePath, output, false, ArchivePolicy::All, true);

        const SessionResult& result = run.result;

        const ManifestFileEntry* purgedIndex =
            findFileEntry(result,
                "archive-index-" + info.at("purged_archive_name"));
        const ManifestFileEntry* emptyIndex =
            findFileEntry(result,
                "archive-index-" + info.at("empty_archive_name"));

        // 404-purged archive index: soft under --allow-missing.
        // Empty-200 archive index: content failure, still hard.
        bool ok = run.ran &&
            result.exitCode == 1 &&
            purgedIndex != nullptr &&
            purgedIndex->purgedFromCdn &&
            emptyIndex != nullptr &&
            emptyIndex->status == FileStatus::Failed &&
            !emptyIndex->purgedFromCdn;

        expect(ok,
            "--allow-missing softens 404 purges only; corrupt "
            "responses still fail the session");

        if (!ok)
            std::cout << run.log << '\n';
    }

    // ---------------------------------------------------------
    // Test 8: patch archives download and verify end-to-end;
    // soft purges keep the exit code at 0.
    // ---------------------------------------------------------
    {
        const std::string output = workDirectory + "/patcharch";
        const SessionRun run = runSession(
            exePath, output, false, ArchivePolicy::None, false,
            ArchivePolicy::All);

        const SessionResult& result = run.result;

        const std::string patchName = info.at("patch_archive_name");
        const ManifestFileEntry* patchArchive =
            findFileEntry(result, "patch-archive-" + patchName);
        const ManifestFileEntry* patchIndex =
            findFileEntry(result, "patch-archive-index-" + patchName);

        bool ok = run.ran &&
            result.exitCode == 0 &&
            patchIndex != nullptr &&
            patchIndex->status == FileStatus::Downloaded &&
            patchIndex->verification ==
                VerificationLevel::IndexStructure &&
            patchArchive != nullptr &&
            patchArchive->status == FileStatus::Downloaded &&
            patchArchive->verification ==
                VerificationLevel::ArchiveFragments &&
            patchArchive->actualSize ==
                strtoll(info.at("patch_archive_size").c_str(),
                    nullptr, 10) &&
            result.summary.patchArchiveCountCompleted == 1;

        expect(ok,
            "Patch archives download with index + fragment "
            "verification; purged loose objects keep exit code 0");

        if (!ok)
            std::cout << run.log << '\n';
    }

    // ---------------------------------------------------------
    // Test 5c: parallel fragment transfer produces identical bytes.
    // ---------------------------------------------------------
    {
        const std::string archiveName = info.at("archive_name");
        const std::string archiveRelative =
            "cdn/data/" + archiveName.substr(0, 2) + "/" +
            archiveName.substr(2, 2) + "/" + archiveName;
        const std::string serialOutput = workDirectory + "/arch_serial";
        const std::string parallelOutput =
            workDirectory + "/arch_parallel";

        const SessionRun serial = runSession(
            exePath, serialOutput, false, ArchivePolicy::All,
            false, ArchivePolicy::None, 1, 0, std::string(),
            std::string(), 1);
        const SessionRun parallel = runSession(
            exePath, parallelOutput, false, ArchivePolicy::All,
            false, ArchivePolicy::None, 1, 0, std::string(),
            std::string(), 4);

        std::vector<uint8_t> serialBytes;
        std::vector<uint8_t> parallelBytes;
        std::string readError;

        const bool readOk =
            readFileWhole(
                serialOutput + "/.acquisition/" + archiveRelative,
                serialBytes, readError) &&
            readFileWhole(
                parallelOutput + "/.acquisition/" + archiveRelative,
                parallelBytes, readError);

        expect(serial.ran && parallel.ran && readOk &&
                !serialBytes.empty() &&
                serialBytes == parallelBytes,
            "Parallel fragment acquisition (jobs=4) produces identical "
            "archive bytes");

        if (!readOk)
            std::cout << readError << '\n';
    }

    std::cout << "\nPassed: " << passedCount
              << "\nFailed: " << failedCount << '\n';

    if (failedCount != 0)
        return 1;

    std::cout << "ALL CDN DOWNLOADER INTEGRATION TESTS PASSED\n";
    return 0;
}
