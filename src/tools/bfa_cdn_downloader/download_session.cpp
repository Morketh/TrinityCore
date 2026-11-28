#include "download_session.hpp"

#include "blte.hpp"
#include "casc_index.hpp"
#include "exe_discovery.hpp"
#include "file_backend.hpp"
#include "hash_utils.hpp"
#include "http_client.hpp"
#include "ngdp_parse.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    namespace
    {
        const uint64_t TsvResponseCap = 4ull * 1024ull * 1024ull;
        const uint64_t ConfigResponseCap = 64ull * 1024ull * 1024ull;
        const unsigned long long ArchiveSizeEstimate =
            268435456ull; // 256 MB, the standard archive size

        std::string jsonEscape(const std::string& text)
        {
            std::string escaped;
            escaped.reserve(text.size() + 8);

            for (size_t i = 0; i < text.size(); ++i)
            {
                const char character = text[i];

                if (character == '"' || character == '\\')
                {
                    escaped.push_back('\\');
                    escaped.push_back(character);
                    continue;
                }

                if (character == '\n')
                {
                    escaped.append("\\n");
                    continue;
                }

                if (character == '\r')
                {
                    escaped.append("\\r");
                    continue;
                }

                if (character == '\t')
                {
                    escaped.append("\\t");
                    continue;
                }

                escaped.push_back(character);
            }

            return escaped;
        }

        std::string hexPairPath(const std::string& hash)
        {
            return hash.substr(0, 2) + "/" + hash.substr(2, 2) +
                "/" + hash;
        }

        bool parseDecimalU64(
            const std::string& text,
            unsigned long long& valueOut)
        {
            if (text.empty())
                return false;

            char* end = nullptr;
            const unsigned long long value =
                strtoull(text.c_str(), &end, 10);

            if (end == nullptr || *end != '\0')
                return false;

            valueOut = value;
            return true;
        }

        struct FileSinkContext
        {
            std::ofstream* stream;
            unsigned long long written;
            unsigned long long cap;

            FileSinkContext()
                : stream(nullptr),
                  written(0),
                  cap(0)
            {
            }
        };

        bool fileSink(
            const uint8_t* data,
            size_t length,
            void* context)
        {
            FileSinkContext* fileContext =
                static_cast<FileSinkContext*>(context);

            if (fileContext->cap > 0 &&
                fileContext->written + length > fileContext->cap)
                return false;

            fileContext->stream->write(
                reinterpret_cast<const char*>(data),
                static_cast<std::streamsize>(length));

            if (!*(fileContext->stream))
                return false;

            fileContext->written += length;
            return true;
        }

        enum class ContentExpectation
        {
            Md5NamedFile,   // MD5(content) must equal the file name
            BlteVerified,   // size (when known) + BLTE frame hashes
            ArchiveData,    // exact size + BLTE magic spot checks
            StructuralIndex // any size accepted at transfer time;
                            // the caller applies the authoritative
                            // index structure check before keeping
                            // the file (config-listed index sizes
                            // are advisory on live CDNs)
        };

        struct DownloadAttempt
        {
            std::string url;
            std::string error;
            long status;

            DownloadAttempt()
                : status(0)
            {
            }
        };

        // Downloads `urls` in order (first success wins) to a
        // temporary file, verifies the content per `expectation`,
        // and renames it into `destinationPath`. Populates the
        // manifest entry. Never publishes unverified content.
        bool downloadVerifiedFile(
            const std::vector<std::string>& urls,
            const std::string& destinationPath,
            const std::string& relativePath,
            const std::string& logicalName,
            const std::string& expectedMd5Name,
            long long expectedSize,
            ContentExpectation expectation,
            const std::vector<uint64_t>& fragmentOffsets,
            const HttpRequestOptions& httpOptions,
            bool verbose,
            std::ostream& log,
            ManifestFileEntry& entryOut,
            std::vector<DownloadAttempt>& attempts,
            bool& allAttemptsNotFoundOut)
        {
            entryOut = ManifestFileEntry();
            allAttemptsNotFoundOut = false;
            entryOut.logicalName = logicalName;
            entryOut.relativeOutputPath = relativePath;
            entryOut.expectedSize = expectedSize;

            if (!urls.empty())
                entryOut.cdnUrl = urls[0];

            const std::string tempPath =
                temporaryPathFor(destinationPath);
            std::string error;

            if (!makeParentDirectories(destinationPath, error))
            {
                entryOut.status = FileStatus::Failed;
                entryOut.detail = error;
                return false;
            }

            // Cleanup any stale temporary file from an earlier
            // interrupted run.
            removeFileIfExists(tempPath, error);

            bool transferred = false;
            std::string usedUrl;

            for (size_t i = 0; i < urls.size() && !transferred; ++i)
            {
                DownloadAttempt attempt;
                attempt.url = urls[i];

                std::ofstream tempStream(
                    tempPath.c_str(), std::ios::binary);

                if (!tempStream)
                {
                    attempt.error = "could not create temporary file";
                    attempts.push_back(attempt);
                    continue;
                }

                FileSinkContext sinkContext;
                sinkContext.stream = &tempStream;
                sinkContext.written = 0;

                // A hard cap guards against runaway responses; when
                // an authoritative size exists allow a small margin
                // of zero, otherwise cap at 512 MB per object.
                if (expectedSize > 0)
                    sinkContext.cap =
                        static_cast<unsigned long long>(expectedSize);
                else
                    sinkContext.cap =
                        512ull * 1024ull * 1024ull;

                HttpResult httpResult;
                std::string httpError;

                const bool ok = httpGet(
                    urls[i],
                    httpOptions,
                    httpResult,
                    fileSink,
                    &sinkContext,
                    httpError);

                tempStream.flush();
                tempStream.close();

                attempt.status = httpResult.status;

                if (!ok)
                {
                    if (httpError.empty())
                        attempt.error = "transfer failed";
                    else
                        attempt.error = httpError;

                    attempts.push_back(attempt);
                    removeFileIfExists(tempPath, error);

                    if (verbose)
                    {
                        log << "  attempt failed: " << urls[i]
                            << " (" << attempt.error << ")\n";
                    }

                    continue;
                }

                // Exact size enforcement: an authoritative size must
                // match byte-for-byte. This rejects the empty-body
                // fake-200 failure mode seen on decommissioned CDNs.
                if (expectedSize >= 0 &&
                    sinkContext.written !=
                        static_cast<unsigned long long>(expectedSize))
                {
                    std::ostringstream sizeText;
                    sizeText << "size mismatch: got "
                        << sinkContext.written << " bytes, expected "
                        << expectedSize;
                    attempt.error = sizeText.str();
                    attempts.push_back(attempt);
                    removeFileIfExists(tempPath, error);

                    if (verbose)
                    {
                        log << "  attempt rejected: " << urls[i]
                            << " (" << attempt.error << ")\n";
                    }

                    continue;
                }

                // An NGDP object is never zero-length (a bare index
                // footer is already 28 bytes), so an empty body is
                // always a fake success even when no authoritative
                // size is known.
                if (sinkContext.written == 0)
                {
                    attempt.error =
                        "empty body rejected (NGDP objects are "
                        "never zero-length)";
                    attempts.push_back(attempt);
                    removeFileIfExists(tempPath, error);

                    if (verbose)
                    {
                        log << "  attempt rejected: " << urls[i]
                            << " (" << attempt.error << ")\n";
                    }

                    continue;
                }

                transferred = true;
                usedUrl = urls[i];
                entryOut.actualSize =
                    static_cast<long long>(sinkContext.written);
            }

            entryOut.cdnUrl = usedUrl;

            if (!transferred)
            {
                entryOut.status = FileStatus::Failed;

                std::string details;
                bool allNotFound = true;

                for (size_t i = 0; i < attempts.size(); ++i)
                {
                    if (i > 0)
                        details += "; ";

                    details += attempts[i].url + ": " +
                        attempts[i].error;

                    if (attempts[i].status != 404)
                        allNotFound = false;
                }

                if (attempts.empty())
                    allNotFound = false;

                allAttemptsNotFoundOut = allNotFound;
                entryOut.detail = details;
                return false;
            }

            // Content verification on the temporary file.
            if (expectation == ContentExpectation::Md5NamedFile)
            {
                std::vector<uint8_t> content;

                if (!readFileWhole(tempPath, content, error))
                {
                    entryOut.status = FileStatus::Failed;
                    entryOut.detail = error;
                    removeFileIfExists(tempPath, error);
                    return false;
                }

                std::string digest;

                if (!computeMd5Hex(content, digest))
                {
                    entryOut.status = FileStatus::Failed;
                    entryOut.detail = "MD5 computation failed";
                    removeFileIfExists(tempPath, error);
                    return false;
                }

                entryOut.actualChecksum = digest;
                entryOut.expectedChecksum = expectedMd5Name;

                if (digest != expectedMd5Name)
                {
                    entryOut.status = FileStatus::Failed;
                    entryOut.detail =
                        "MD5 of content does not match the "
                        "authoritative file name";
                    entryOut.verification = VerificationLevel::None;
                    removeFileIfExists(tempPath, error);
                    return false;
                }

                entryOut.verification =
                    VerificationLevel::ChecksumMd5;
            }

            if (expectation == ContentExpectation::BlteVerified)
            {
                VerificationLevel level = VerificationLevel::None;

                if (!verifyBlteFile(
                        tempPath, expectedSize, level, error))
                {
                    entryOut.status = FileStatus::Failed;
                    entryOut.detail =
                        "content verification failed: " + error;
                    removeFileIfExists(tempPath, error);
                    return false;
                }

                entryOut.verification = level;
            }

            if (expectation == ContentExpectation::ArchiveData)
            {
                // Spot-check the BLTE magic at every indexed
                // fragment offset.
                std::ifstream archiveStream(
                    tempPath.c_str(), std::ios::binary);

                if (!archiveStream)
                {
                    entryOut.status = FileStatus::Failed;
                    entryOut.detail =
                        "could not re-open archive for fragment "
                        "verification";
                    removeFileIfExists(tempPath, error);
                    return false;
                }

                for (size_t i = 0; i < fragmentOffsets.size(); ++i)
                {
                    char magic[4] = {0, 0, 0, 0};
                    archiveStream.seekg(
                        static_cast<std::streamoff>(
                            fragmentOffsets[i]),
                        std::ios::beg);
                    archiveStream.read(magic, 4);

                    const bool magicOk =
                        archiveStream.gcount() == 4 &&
                        magic[0] == 'B' && magic[1] == 'L' &&
                        magic[2] == 'T' && magic[3] == 'E';

                    if (!magicOk)
                    {
                        std::ostringstream offsetText;
                        offsetText << "fragment at offset "
                            << fragmentOffsets[i]
                            << " does not start with the BLTE magic";
                        entryOut.status = FileStatus::Failed;
                        entryOut.detail = offsetText.str();
                        removeFileIfExists(tempPath, error);
                        return false;
                    }
                }

                entryOut.verification =
                    VerificationLevel::ArchiveFragments;
            }

            if (!renameReplace(tempPath, destinationPath, error))
            {
                entryOut.status = FileStatus::Failed;
                entryOut.detail = error;
                removeFileIfExists(tempPath, error);
                return false;
            }

            entryOut.status = FileStatus::Downloaded;
            return true;
        }

        // Verifies an already-present file with the same rules used
        // for downloads, so existing files are revalidated before
        // being skipped.
        bool validateExistingFile(
            const std::string& path,
            const std::string& expectedMd5Name,
            long long expectedSize,
            ContentExpectation expectation,
            ManifestFileEntry& entryOut,
            std::string& detailOut)
        {
            const long long actualSize = fileSize(path);

            if (actualSize < 0)
            {
                detailOut = "file disappeared during validation";
                return false;
            }

            entryOut.actualSize = actualSize;

            if (expectedSize >= 0 && actualSize != expectedSize)
            {
                detailOut = "existing file size mismatch";
                return false;
            }

            if (expectation == ContentExpectation::Md5NamedFile)
            {
                std::vector<uint8_t> content;
                std::string error;

                if (!readFileWhole(path, content, error))
                {
                    detailOut = error;
                    return false;
                }

                std::string digest;

                if (!computeMd5Hex(content, digest))
                {
                    detailOut = "MD5 computation failed";
                    return false;
                }

                entryOut.actualChecksum = digest;
                entryOut.expectedChecksum = expectedMd5Name;

                if (digest != expectedMd5Name)
                {
                    detailOut =
                        "existing file MD5 does not match its name";
                    return false;
                }

                entryOut.verification =
                    VerificationLevel::ChecksumMd5;
                return true;
            }

            if (expectation == ContentExpectation::BlteVerified)
            {
                VerificationLevel level = VerificationLevel::None;
                std::string error;

                if (!verifyBlteFile(
                        path, expectedSize, level, error))
                {
                    detailOut = error;
                    return false;
                }

                entryOut.verification = level;
                return true;
            }

            // ArchiveData revalidation of an existing file would
            // require its index entries; callers handle archives
            // separately.
            detailOut.clear();
            return true;
        }

        std::string timestampNow()
        {
            const std::time_t now = std::time(nullptr);
            struct tm* utc = gmtime(&now);
            char buffer[32];

            if (utc == nullptr)
                return std::string();

            std::strftime(buffer, sizeof(buffer),
                "%Y-%m-%dT%H:%M:%SZ", utc);
            return std::string(buffer);
        }
    }

    std::string currentUtcTimestamp()
    {
        return timestampNow();
    }

    std::string renderManifestJson(
        const CliOptions& options,
        const SessionResult& result,
        const std::string& timestampUtc)
    {
        std::ostringstream json;
        json << "{\n";
        json << "  \"manifest_version\": 1,\n";
        json << "  \"tool\": \"bfa_cdn_downloader\",\n";
        json << "  \"timestamp_utc\": \""
            << jsonEscape(timestampUtc) << "\",\n";
        json << "  \"dry_run\": ";

        if (options.dryRun)
            json << "true";
        else
            json << "false";

        json << ",\n";
        json << "  \"exit_code\": " << result.exitCode << ",\n";
        json << "  \"source_executable\": {\n";
        json << "    \"sha256\": \""
            << jsonEscape(result.exeSha256) << "\",\n";
        json << "    \"size\": " << result.exeSize << "\n";
        json << "  },\n";
        json << "  \"discovery\": {\n";
        json << "    \"versions_url\": \""
            << jsonEscape(result.endpoints.versionsUrl) << "\",\n";
        json << "    \"versions_url_file_offset\": "
            << result.endpoints.versionsUrlFileOffset << ",\n";
        json << "    \"cdns_url\": \""
            << jsonEscape(result.endpoints.cdnsUrl) << "\",\n";
        json << "    \"cdns_url_file_offset\": "
            << result.endpoints.cdnsUrlFileOffset << ",\n";
        json << "    \"build_id\": \""
            << jsonEscape(result.endpoints.buildId) << "\",\n";
        json << "    \"legacy_blizzard_depot_template_present\": ";

        if (result.endpoints.legacyDepotTemplateFound)
            json << "true";
        else
            json << "false";

        json << "\n  },\n";
        json << "  \"build_identity\": {\n";
        json << "    \"region\": \""
            << jsonEscape(result.versions.region) << "\",\n";
        json << "    \"build_id\": \""
            << jsonEscape(result.versions.buildId) << "\",\n";
        json << "    \"versions_name\": \""
            << jsonEscape(result.versions.versionsName) << "\",\n";
        json << "    \"build_name\": \""
            << jsonEscape(result.buildConfig.buildName) << "\",\n";
        json << "    \"build_uid\": \""
            << jsonEscape(result.buildConfig.buildUid) << "\",\n";
        json << "    \"build_product\": \""
            << jsonEscape(result.buildConfig.buildProduct) << "\",\n";
        json << "    \"product_config\": \""
            << jsonEscape(result.versions.productConfig) << "\",\n";
        json << "    \"build_config_hash\": \""
            << jsonEscape(result.buildConfigHash) << "\",\n";
        json << "    \"cdn_config_hash\": \""
            << jsonEscape(result.cdnConfigHash) << "\"\n";
        json << "  },\n";
        json << "  \"cdn\": {\n";
        json << "    \"path\": \""
            << jsonEscape(result.cdns.path) << "\",\n";
        json << "    \"hosts\": [";

        for (size_t i = 0; i < result.cdns.hosts.size(); ++i)
        {
            if (i > 0)
                json << ", ";

            json << "\"" << jsonEscape(result.cdns.hosts[i]) << "\"";
        }

        json << "],\n";
        json << "    \"config_path\": \""
            << jsonEscape(result.cdns.configPath) << "\"\n";
        json << "  },\n";
        json << "  \"asset_summary\": {\n";
        json << "    \"metadata_files_planned\": "
            << result.summary.metadataFilesPlanned << ",\n";
        json << "    \"metadata_files_completed\": "
            << result.summary.metadataFilesCompleted << ",\n";
        json << "    \"archives_total\": "
            << result.summary.archiveCountTotal << ",\n";
        json << "    \"archives_planned\": "
            << result.summary.archiveCountPlanned << ",\n";
        json << "    \"archives_completed\": "
            << result.summary.archiveCountCompleted << ",\n";
        json << "    \"patch_archives_total\": "
            << result.summary.patchArchiveCountTotal << ",\n";
        json << "    \"patch_archives_planned\": "
            << result.summary.patchArchiveCountPlanned << ",\n";
        json << "    \"patch_archives_completed\": "
            << result.summary.patchArchiveCountCompleted << ",\n";
        json << "    \"metadata_bytes_expected\": "
            << result.summary.metadataBytesExpected << ",\n";
        json << "    \"archive_index_bytes_expected\": "
            << result.summary.archiveIndexBytesExpected << ",\n";
        json << "    \"archive_bytes_estimated\": "
            << result.summary.archiveBytesEstimated << "\n";
        json << "  },\n";
        json << "  \"files\": [\n";

        for (size_t i = 0; i < result.files.size(); ++i)
        {
            const ManifestFileEntry& file = result.files[i];

            json << "    {\n";
            json << "      \"logical_name\": \""
                << jsonEscape(file.logicalName) << "\",\n";
            json << "      \"cdn_url\": \""
                << jsonEscape(file.cdnUrl) << "\",\n";
            json << "      \"relative_output_path\": \""
                << jsonEscape(file.relativeOutputPath) << "\",\n";
            json << "      \"expected_size\": "
                << file.expectedSize << ",\n";
            json << "      \"actual_size\": "
                << file.actualSize << ",\n";
            json << "      \"expected_checksum\": \""
                << jsonEscape(file.expectedChecksum) << "\",\n";
            json << "      \"actual_checksum\": \""
                << jsonEscape(file.actualChecksum) << "\",\n";
            json << "      \"verification\": \""
                << verificationLevelName(file.verification)
                << "\",\n";
            json << "      \"status\": \""
                << fileStatusName(file.status) << "\",\n";

            if (file.purgedFromCdn)
                json << "      \"purged_from_cdn\": true,\n";
            else
                json << "      \"purged_from_cdn\": false,\n";

            json << "      \"detail\": \""
                << jsonEscape(file.detail) << "\"\n";

            if (i + 1 < result.files.size())
                json << "    },\n";
            else
                json << "    }\n";
        }

        json << "  ],\n";
        json << "  \"warnings\": [";

        for (size_t i = 0; i < result.warnings.size(); ++i)
        {
            if (i > 0)
                json << ", ";

            json << "\"" << jsonEscape(result.warnings[i]) << "\"";
        }

        json << "],\n";
        json << "  \"unresolved\": [";

        for (size_t i = 0; i < result.unresolved.size(); ++i)
        {
            if (i > 0)
                json << ", ";

            json << "\"" << jsonEscape(result.unresolved[i]) << "\"";
        }

        json << "]\n";
        json << "}\n";
        return json.str();
    }

    bool runDownloadSession(
        const CliOptions& options,
        SessionResult& result,
        std::ostream& log)
    {
        result = SessionResult();

        std::string error;

        // ---------------------------------------------------------
        // Step 1: executable identity and static discovery.
        // ---------------------------------------------------------
        std::vector<uint8_t> exeBytes;

        if (!readFileWhole(options.exePath, exeBytes, error))
        {
            log << "Discovery: FAILED (" << error << ")\n";
            return false;
        }

        result.exeSize = static_cast<long long>(exeBytes.size());

        if (!computeSha256Hex(exeBytes, result.exeSha256))
        {
            log << "Discovery: FAILED (SHA-256 computation)\n";
            return false;
        }

        if (!discoverCdnEndpoints(exeBytes, result.endpoints))
        {
            log << "Discovery: FAILED (no NGDP endpoint pair found "
                   "in the executable)\n";
            return false;
        }

        result.discoverySucceeded = true;

        log << "Discovery: PASS\n";
        log << "  Executable: " << options.exePath << '\n';
        log << "  Executable size: " << result.exeSize << " bytes\n";
        log << "  Executable SHA-256: " << result.exeSha256 << '\n';
        log << "  Versions endpoint: "
            << result.endpoints.versionsUrl
            << " (file offset 0x" << std::hex
            << result.endpoints.versionsUrlFileOffset << std::dec
            << ")\n";
        log << "  CDNs endpoint: " << result.endpoints.cdnsUrl
            << " (file offset 0x" << std::hex
            << result.endpoints.cdnsUrlFileOffset << std::dec
            << ")\n";
        log << "  Build id from executable: "
            << result.endpoints.buildId << '\n';

        if (result.endpoints.legacyDepotTemplateFound)
        {
            result.warnings.push_back(
                "executable still contains the stock Blizzard NGDP "
                "depot URL template (${region}.depot.battle.net); "
                "the active endpoints found are the ones reported "
                "above");
        }

        // Free the executable bytes; they are no longer needed.
        std::vector<uint8_t>().swap(exeBytes);

        if (!makeDirectoriesRecursive(options.outputDirectory, error))
        {
            log << "Output directory: FAILED (" << error << ")\n";
            return false;
        }

        HttpRequestOptions httpOptions;
        httpOptions.timeoutSeconds = options.timeoutSeconds;
        httpOptions.allowInsecureTls = options.allowInsecureTls;

        // ---------------------------------------------------------
        // Step 2: versions + cdns tables.
        // ---------------------------------------------------------
        std::string versionsContent;
        HttpResult versionsHttp;

        if (!httpGetToString(
                result.endpoints.versionsUrl,
                httpOptions,
                versionsHttp,
                versionsContent,
                TsvResponseCap,
                error))
        {
            log << "Versions retrieval: FAILED (" << error << ")\n";
            return false;
        }

        std::vector<std::string> versionsColumns;
        std::vector<std::vector<std::string> > versionsRows;

        if (!parseNgdpTsv(
                versionsContent, versionsColumns, versionsRows,
                error))
        {
            log << "Versions parse: FAILED (" << error << ")\n";
            return false;
        }

        std::vector<std::string> versionsRow;

        if (!selectTsvRow(
                versionsColumns, versionsRows, options.region,
                versionsRow, error))
        {
            log << "Versions region select: FAILED (" << error
                << ")\n";
            return false;
        }

        if (!parseVersionsRow(
                versionsColumns, versionsRow, result.versions,
                error))
        {
            log << "Versions row parse: FAILED (" << error << ")\n";
            return false;
        }

        if (!result.endpoints.buildId.empty() &&
            !result.versions.buildId.empty() &&
            result.endpoints.buildId != result.versions.buildId)
        {
            log << "Build identity: FAILED (executable embeds build "
                << result.endpoints.buildId
                << " but the versions table reports "
                << result.versions.buildId << ")\n";
            return false;
        }

        result.buildConfigHash = result.versions.buildConfig;
        result.cdnConfigHash = result.versions.cdnConfig;

        std::string cdnsContent;
        HttpResult cdnsHttp;

        if (!httpGetToString(
                result.endpoints.cdnsUrl,
                httpOptions,
                cdnsHttp,
                cdnsContent,
                TsvResponseCap,
                error))
        {
            log << "CDNs retrieval: FAILED (" << error << ")\n";
            return false;
        }

        std::vector<std::string> cdnsColumns;
        std::vector<std::vector<std::string> > cdnsRows;

        if (!parseNgdpTsv(
                cdnsContent, cdnsColumns, cdnsRows, error))
        {
            log << "CDNs parse: FAILED (" << error << ")\n";
            return false;
        }

        std::vector<std::string> cdnsRow;

        if (!selectTsvRow(
                cdnsColumns, cdnsRows, options.region, cdnsRow,
                error))
        {
            log << "CDNs region select: FAILED (" << error << ")\n";
            return false;
        }

        if (!parseCdnsRow(
                cdnsColumns, cdnsRow, result.cdns, error))
        {
            log << "CDNs row parse: FAILED (" << error << ")\n";
            return false;
        }

        // Persist the resolved tables as evidence copies.
        {
            std::vector<uint8_t> versionsBytes(
                versionsContent.begin(), versionsContent.end());
            std::vector<uint8_t> cdnsBytes(
                cdnsContent.begin(), cdnsContent.end());

            const std::string versionsPath = joinPath(
                options.outputDirectory, "cdn/versions.tsv");
            const std::string cdnsPath = joinPath(
                options.outputDirectory, "cdn/cdns.tsv");

            makeParentDirectories(versionsPath, error);
            makeParentDirectories(cdnsPath, error);
            writeFileWhole(versionsPath, versionsBytes, error);
            writeFileWhole(cdnsPath, cdnsBytes, error);
        }

        // Build per-host base URLs.
        std::vector<std::string> hostBases;

        for (size_t i = 0; i < result.cdns.hosts.size(); ++i)
        {
            std::string base = "http://" + result.cdns.hosts[i];

            if (!result.cdns.path.empty())
                base += "/" + result.cdns.path;

            hostBases.push_back(base);
        }

        // The discovery root is deliberately NOT used as a fallback
        // host: on the Firestorm deployment it is a PHP front end
        // that answers every path with an empty HTTP 200, which
        // poisons purge (404) classification. The TSV hosts are
        // authoritative - the real client only ever uses those
        // (confirmed by first-startup packet capture).

        log << "NGDP chain: RESOLVED\n";
        log << "  Region: " << result.versions.region << '\n';
        log << "  Build id: " << result.versions.buildId << '\n';
        log << "  Versions name: " << result.versions.versionsName
            << '\n';
        log << "  Build config: " << result.buildConfigHash << '\n';
        log << "  CDN config: " << result.cdnConfigHash << '\n';
        log << "  Product config: "
            << result.versions.productConfig << '\n';
        log << "  CDN path: " << result.cdns.path << '\n';
        log << "  CDN hosts:";

        for (size_t i = 0; i < result.cdns.hosts.size(); ++i)
            log << ' ' << result.cdns.hosts[i];

        log << '\n';

        result.metadataChainResolved = true;

        // ---------------------------------------------------------
        // Step 3: build + CDN configuration files.
        // ---------------------------------------------------------
        std::vector<std::string> configUrls;

        for (size_t i = 0; i < hostBases.size(); ++i)
        {
            configUrls.push_back(
                hostBases[i] + "/config/" +
                hexPairPath(result.buildConfigHash));
        }

        ManifestFileEntry buildConfigEntry;
        std::vector<DownloadAttempt> buildAttempts;
        bool buildConfigPurged = false;
        const std::string buildConfigRel =
            "cdn/config/" + hexPairPath(result.buildConfigHash);
        const std::string buildConfigPath = joinPath(
            options.outputDirectory, buildConfigRel);

        std::string existingDetail;
        ManifestFileEntry existingEntry;
        bool haveBuildConfigContent = false;
        std::string buildConfigContent;

        if (pathExists(buildConfigPath) &&
            validateExistingFile(
                buildConfigPath, result.buildConfigHash, -1,
                ContentExpectation::Md5NamedFile, existingEntry,
                existingDetail))
        {
            buildConfigEntry = existingEntry;
            buildConfigEntry.logicalName = "build-config";
            buildConfigEntry.relativeOutputPath = buildConfigRel;
            buildConfigEntry.cdnUrl = configUrls[0];
            buildConfigEntry.status = FileStatus::SkippedExisting;

            std::vector<uint8_t> content;

            if (readFileWhole(buildConfigPath, content, error))
            {
                buildConfigContent.assign(
                    content.begin(), content.end());
                haveBuildConfigContent = true;
            }
        }
        else if (downloadVerifiedFile(
            configUrls, buildConfigPath, buildConfigRel,
            "build-config", result.buildConfigHash, -1,
            ContentExpectation::Md5NamedFile,
            std::vector<uint64_t>(), httpOptions,
            options.verbose, log, buildConfigEntry,
            buildAttempts, buildConfigPurged))
        {
            // Configuration files are part of chain resolution, not
            // asset downloads: they are fetched even in dry-run mode
            // so the scope report reflects the real build config.
            std::vector<uint8_t> content;

            if (readFileWhole(buildConfigPath, content, error))
                buildConfigContent.assign(
                    content.begin(), content.end());

            haveBuildConfigContent = true;

            if (options.dryRun)
                buildConfigEntry.status = FileStatus::DryRun;
        }

        result.files.push_back(buildConfigEntry);

        std::vector<std::string> cdnConfigUrls;

        for (size_t i = 0; i < hostBases.size(); ++i)
        {
            cdnConfigUrls.push_back(
                hostBases[i] + "/config/" +
                hexPairPath(result.cdnConfigHash));
        }

        ManifestFileEntry cdnConfigEntry;
        std::vector<DownloadAttempt> cdnAttempts;
        bool cdnConfigPurged = false;
        const std::string cdnConfigRel =
            "cdn/config/" + hexPairPath(result.cdnConfigHash);
        const std::string cdnConfigPath = joinPath(
            options.outputDirectory, cdnConfigRel);

        std::string cdnConfigContent;
        bool haveCdnConfigContent = false;

        existingEntry = ManifestFileEntry();
        existingDetail.clear();

        if (pathExists(cdnConfigPath) &&
            validateExistingFile(
                cdnConfigPath, result.cdnConfigHash, -1,
                ContentExpectation::Md5NamedFile, existingEntry,
                existingDetail))
        {
            cdnConfigEntry = existingEntry;
            cdnConfigEntry.logicalName = "cdn-config";
            cdnConfigEntry.relativeOutputPath = cdnConfigRel;
            cdnConfigEntry.cdnUrl = cdnConfigUrls[0];
            cdnConfigEntry.status = FileStatus::SkippedExisting;

            std::vector<uint8_t> content;

            if (readFileWhole(cdnConfigPath, content, error))
            {
                cdnConfigContent.assign(
                    content.begin(), content.end());
                haveCdnConfigContent = true;
            }
        }
        else if (downloadVerifiedFile(
            cdnConfigUrls, cdnConfigPath, cdnConfigRel,
            "cdn-config", result.cdnConfigHash, -1,
            ContentExpectation::Md5NamedFile,
            std::vector<uint64_t>(), httpOptions,
            options.verbose, log, cdnConfigEntry, cdnAttempts,
            cdnConfigPurged))
        {
            std::vector<uint8_t> content;

            if (readFileWhole(cdnConfigPath, content, error))
                cdnConfigContent.assign(
                    content.begin(), content.end());

            haveCdnConfigContent = true;

            if (options.dryRun)
                cdnConfigEntry.status = FileStatus::DryRun;
        }

        result.files.push_back(cdnConfigEntry);

        if (!haveBuildConfigContent)
        {
            if (!options.dryRun)
            {
                log << "Build configuration: FAILED (see manifest)\n";
                result.exitCode = 1;
                return true;
            }
        }

        if (haveBuildConfigContent)
        {
            KeyValueConfig buildKv;

            if (!parseKeyValueConfig(
                    buildConfigContent, buildKv, error))
            {
                log << "Build configuration parse: FAILED ("
                    << error << ")\n";
                result.exitCode = 1;
                return true;
            }

            if (!parseBuildConfig(
                    buildKv, result.buildConfig, error))
            {
                log << "Build configuration parse: FAILED ("
                    << error << ")\n";
                result.exitCode = 1;
                return true;
            }
        }

        if (haveCdnConfigContent)
        {
            KeyValueConfig cdnKv;

            if (!parseKeyValueConfig(
                    cdnConfigContent, cdnKv, error))
            {
                log << "CDN configuration parse: FAILED ("
                    << error << ")\n";
                result.exitCode = 1;
                return true;
            }

            if (!parseCdnConfig(cdnKv, result.cdnConfig, error))
            {
                log << "CDN configuration parse: FAILED ("
                    << error << ")\n";
                result.exitCode = 1;
                return true;
            }
        }

        if (result.buildConfig.valid)
        {
            log << "Build identity: "
                << result.buildConfig.buildName
                << " (uid=" << result.buildConfig.buildUid
                << ", product=" << result.buildConfig.buildProduct
                << ")\n";
        }

        if (result.cdnConfig.valid)
        {
            log << "Archives: "
                << result.cdnConfig.archives.size()
                << " data, "
                << result.cdnConfig.patchArchives.size()
                << " patch\n";
        }

        // ---------------------------------------------------------
        // Step 4: plan metadata files and estimate scope.
        // ---------------------------------------------------------
        struct MetadataPlanEntry
        {
            std::string logicalName;
            std::string hash;
            long long expectedSize;
        };

        std::vector<MetadataPlanEntry> metadataPlan;

        if (result.buildConfig.valid)
        {
            MetadataPlanEntry rootEntry;
            rootEntry.logicalName = "root";
            rootEntry.hash = result.buildConfig.root;
            rootEntry.expectedSize = -1;

            unsigned long long rootSize = 0;

            if (parseDecimalU64(
                    result.buildConfig.rootSize, rootSize))
                rootEntry.expectedSize =
                    static_cast<long long>(rootSize);

            metadataPlan.push_back(rootEntry);

            MetadataPlanEntry encodingEntry;
            encodingEntry.logicalName = "encoding";
            encodingEntry.hash = result.buildConfig.encoding;
            encodingEntry.expectedSize = -1;

            unsigned long long encodingSize = 0;

            if (parseDecimalU64(
                    result.buildConfig.encodingSize, encodingSize))
            {
                encodingEntry.expectedSize =
                    static_cast<long long>(encodingSize);
                result.summary.metadataBytesExpected += encodingSize;
            }

            metadataPlan.push_back(encodingEntry);

            const char* pairNames[] =
                {"install", "download", "size"};
            const std::vector<std::string>* hashLists[] =
                {&result.buildConfig.install,
                 &result.buildConfig.download,
                 &result.buildConfig.size};
            const std::vector<std::string>* sizeLists[] =
                {&result.buildConfig.installSizes,
                 &result.buildConfig.downloadSizes,
                 &result.buildConfig.sizeSizes};

            for (size_t p = 0; p < 3; ++p)
            {
                const std::vector<std::string>& hashes =
                    *hashLists[p];
                const std::vector<std::string>& sizes =
                    *sizeLists[p];

                if (hashes.empty())
                    continue;

                MetadataPlanEntry entry;
                entry.logicalName = pairNames[p];
                entry.hash = hashes[0];
                entry.expectedSize = -1;

                unsigned long long size = 0;

                if (!sizes.empty() &&
                    parseDecimalU64(sizes[0], size))
                {
                    entry.expectedSize =
                        static_cast<long long>(size);
                    result.summary.metadataBytesExpected += size;
                }

                if (hashes.size() > 1)
                {
                    result.unresolved.push_back(
                        std::string(pairNames[p]) +
                        " manifest lists additional variants "
                        "beyond the first; only the first is "
                        "downloaded");
                }

                metadataPlan.push_back(entry);
            }
        }

        result.summary.metadataFilesPlanned = metadataPlan.size();
        result.summary.archiveCountTotal =
            result.cdnConfig.archives.size();

        size_t plannedArchives = 0;

        if (options.archivePolicy == ArchivePolicy::All)
            plannedArchives = result.cdnConfig.archives.size();

        if (options.archivePolicy == ArchivePolicy::Limited)
        {
            plannedArchives = options.maxArchives;

            if (plannedArchives > result.cdnConfig.archives.size())
                plannedArchives = result.cdnConfig.archives.size();
        }

        result.summary.archiveCountPlanned = plannedArchives;

        result.summary.patchArchiveCountTotal =
            result.cdnConfig.patchArchives.size();

        size_t plannedPatchArchives = 0;

        if (options.patchArchivePolicy == ArchivePolicy::All)
        {
            plannedPatchArchives =
                result.cdnConfig.patchArchives.size();
        }

        if (options.patchArchivePolicy == ArchivePolicy::Limited)
        {
            plannedPatchArchives = options.maxPatchArchives;

            if (plannedPatchArchives >
                result.cdnConfig.patchArchives.size())
            {
                plannedPatchArchives =
                    result.cdnConfig.patchArchives.size();
            }
        }

        result.summary.patchArchiveCountPlanned =
            plannedPatchArchives;

        for (size_t i = 0; i < result.cdnConfig.archiveIndexSizes.size() &&
            i < plannedArchives; ++i)
        {
            result.summary.archiveIndexBytesExpected +=
                result.cdnConfig.archiveIndexSizes[i];
        }

        result.summary.archiveBytesEstimated =
            ArchiveSizeEstimate *
            static_cast<unsigned long long>(plannedArchives);

        for (size_t i = 0;
            i < result.cdnConfig.patchArchiveIndexSizes.size() &&
            i < plannedPatchArchives; ++i)
        {
            result.summary.archiveIndexBytesExpected +=
                result.cdnConfig.patchArchiveIndexSizes[i];
        }

        result.summary.archiveBytesEstimated +=
            ArchiveSizeEstimate *
            static_cast<unsigned long long>(plannedPatchArchives);

        // ---------------------------------------------------------
        // Step 5: report findings.
        // ---------------------------------------------------------
        log << "Planned metadata files: "
            << metadataPlan.size() << '\n';

        for (size_t i = 0; i < metadataPlan.size(); ++i)
        {
            log << "  " << metadataPlan[i].logicalName << " "
                << metadataPlan[i].hash;

            if (metadataPlan[i].expectedSize >= 0)
                log << " (" << metadataPlan[i].expectedSize
                    << " bytes)";
            else
                log << " (size unknown)";

            log << '\n';
        }

        log << "Archives: " << plannedArchives << " of "
            << result.cdnConfig.archives.size()
            << " planned; index bytes expected "
            << result.summary.archiveIndexBytesExpected
            << "; archive bytes estimated "
            << result.summary.archiveBytesEstimated << '\n';
        log << "Patch archives: " << plannedPatchArchives << " of "
            << result.cdnConfig.patchArchives.size() << " planned\n";
        log << "Output directory: " << options.outputDirectory
            << '\n';

        if (options.dryRun)
        {
            log << "Dry run: resolved and reported without "
                   "downloading assets\n";

            for (size_t i = 0; i < metadataPlan.size(); ++i)
            {
                ManifestFileEntry entry;
                entry.logicalName = metadataPlan[i].logicalName;
                entry.relativeOutputPath =
                    "cdn/config/" +
                    hexPairPath(metadataPlan[i].hash);

                if (!hostBases.empty())
                {
                    entry.cdnUrl =
                        hostBases[0] + "/config/" +
                        hexPairPath(metadataPlan[i].hash);
                }

                entry.expectedSize = metadataPlan[i].expectedSize;
                entry.status = FileStatus::DryRun;
                result.files.push_back(entry);
            }

            result.exitCode = 0;
            return true;
        }

        // ---------------------------------------------------------
        // Step 6: metadata downloads.
        // ---------------------------------------------------------
        for (size_t i = 0; i < metadataPlan.size(); ++i)
        {
            const MetadataPlanEntry& plan = metadataPlan[i];
            const std::string relativePath =
                "cdn/config/" + hexPairPath(plan.hash);
            const std::string destination = joinPath(
                options.outputDirectory, relativePath);

            std::vector<std::string> urls;

            for (size_t h = 0; h < hostBases.size(); ++h)
            {
                urls.push_back(
                    hostBases[h] + "/config/" +
                    hexPairPath(plan.hash));
            }

            for (size_t h = 0; h < hostBases.size(); ++h)
            {
                urls.push_back(
                    hostBases[h] + "/data/" +
                    hexPairPath(plan.hash));
            }

            ManifestFileEntry entry;
            existingEntry = ManifestFileEntry();
            existingDetail.clear();

            if (pathExists(destination) &&
                validateExistingFile(
                    destination, std::string(),
                    plan.expectedSize,
                    ContentExpectation::BlteVerified,
                    existingEntry, existingDetail))
            {
                entry = existingEntry;
                entry.logicalName = plan.logicalName;
                entry.relativeOutputPath = relativePath;
                entry.cdnUrl = urls[0];
                entry.expectedSize = plan.expectedSize;
                entry.status = FileStatus::SkippedExisting;
                result.files.push_back(entry);
                result.summary.metadataFilesCompleted += 1;

                if (options.verbose)
                {
                    log << "  " << plan.logicalName
                        << ": existing file revalidated, skipped\n";
                }

                continue;
            }

            std::vector<DownloadAttempt> attempts;
            bool purged = false;

            const bool ok = downloadVerifiedFile(
                urls, destination, relativePath,
                plan.logicalName, std::string(),
                plan.expectedSize,
                ContentExpectation::BlteVerified,
                std::vector<uint64_t>(), httpOptions,
                options.verbose, log, entry, attempts, purged);

            if (!ok && purged)
            {
                // Loose metadata objects are commonly purged from
                // private CDNs (the client itself does not need them:
                // encoding/root live inside the archives). Record the
                // purge prominently but do not fail the session.
                entry.purgedFromCdn = true;
                entry.detail =
                    "HTTP 404 on every candidate host/path - object "
                    "purged from this CDN";
                result.warnings.push_back(
                    plan.logicalName + " (" + plan.hash +
                    ") is not available on the CDN (purged); it is "
                    "recoverable from the archives when present");
            }

            result.files.push_back(entry);

            if (ok)
                result.summary.metadataFilesCompleted += 1;

            if (!ok && options.verbose)
            {
                log << "  " << plan.logicalName << ": FAILED ("
                    << entry.detail << ")\n";
            }
        }

        // ---------------------------------------------------------
        // Step 7: loose file indices, archive indices and archives.
        // ---------------------------------------------------------

        // Loose-file indices (file-index / patch-file-index) list
        // unarchived CDN objects. They follow the same index format
        // and naming chain (MD5(footer) == file name).
        {
            std::vector<std::string> looseNames;
            std::vector<std::string> looseHashes;
            std::vector<long long> looseSizes;

            if (!result.cdnConfig.fileIndex.empty())
            {
                looseNames.push_back("file-index");
                looseHashes.push_back(result.cdnConfig.fileIndex);
                looseSizes.push_back(static_cast<long long>(
                    result.cdnConfig.fileIndexSize));
            }

            if (!result.cdnConfig.patchFileIndex.empty())
            {
                looseNames.push_back("patch-file-index");
                looseHashes.push_back(
                    result.cdnConfig.patchFileIndex);
                looseSizes.push_back(static_cast<long long>(
                    result.cdnConfig.patchFileIndexSize));
            }

            for (size_t i = 0; i < looseHashes.size(); ++i)
            {
                const std::string looseHash = looseHashes[i];
                const long long looseSize = looseSizes[i];
                const std::string relativePath =
                    "cdn/data/" + hexPairPath(looseHash);
                const std::string destination = joinPath(
                    options.outputDirectory, relativePath);

                std::vector<std::string> urls;

                for (size_t h = 0; h < hostBases.size(); ++h)
                {
                    urls.push_back(
                        hostBases[h] + "/data/" +
                        hexPairPath(looseHash));
                }

                for (size_t h = 0; h < hostBases.size(); ++h)
                {
                    urls.push_back(
                        hostBases[h] + "/config/" +
                        hexPairPath(looseHash));
                }

                ManifestFileEntry entry;
                bool looseUsable = false;

                // Config-listed loose index sizes are advisory; the
                // structural chain is authoritative (same policy as
                // archive indices).
                if (pathExists(destination))
                {
                    std::vector<uint8_t> content;

                    if (readFileWhole(destination, content, error))
                    {
                        ArchiveIndexInfo info;
                        std::string indexError;

                        if (parseAndVerifyArchiveIndex(
                                content, looseHash, info,
                                indexError))
                        {
                            entry.actualSize =
                                static_cast<long long>(
                                    content.size());
                            entry.verification =
                                VerificationLevel::IndexStructure;
                            entry.expectedChecksum = looseHash;
                            entry.actualChecksum = looseHash;
                            entry.status =
                                FileStatus::SkippedExisting;
                            looseUsable = true;
                        }
                    }
                }

                if (!looseUsable)
                {
                    std::vector<DownloadAttempt> attempts;
                    std::vector<uint64_t> noFragments;
                    bool purged = false;

                    const bool ok = downloadVerifiedFile(
                        urls, destination, relativePath,
                        looseNames[i], std::string(), -1,
                        ContentExpectation::StructuralIndex,
                        noFragments, httpOptions, options.verbose,
                        log, entry, attempts, purged);

                    if (ok)
                    {
                        std::vector<uint8_t> content;

                        if (readFileWhole(
                                destination, content, error))
                        {
                            ArchiveIndexInfo info;
                            std::string indexError;

                            if (parseAndVerifyArchiveIndex(
                                    content, looseHash, info,
                                    indexError))
                            {
                                entry.verification =
                                    VerificationLevel::
                                        IndexStructure;
                                entry.expectedChecksum = looseHash;
                                entry.actualChecksum = looseHash;

                                if (looseSize >= 0 &&
                                    static_cast<long long>(
                                        content.size()) != looseSize)
                                {
                                    result.warnings.push_back(
                                        looseNames[i] +
                                        ": served size differs "
                                        "from the config-listed "
                                        "size (advisory); "
                                        "structural verification "
                                        "is authoritative and "
                                        "passed");
                                }
                            }
                            else
                            {
                                entry.status = FileStatus::Failed;
                                entry.detail = indexError;
                                removeFileIfExists(
                                    destination, error);
                            }
                        }
                    }
                    else if (purged)
                    {
                        entry.purgedFromCdn = true;
                        entry.detail =
                            "HTTP 404 on every candidate host/path "
                            "- object purged from this CDN";
                        result.warnings.push_back(
                            looseNames[i] +
                            " is not available on the CDN "
                            "(purged)");
                    }
                }

                entry.logicalName = looseNames[i];

                if (entry.relativeOutputPath.empty())
                    entry.relativeOutputPath = relativePath;

                if (entry.cdnUrl.empty() && !urls.empty())
                    entry.cdnUrl = urls[0];

                if (entry.expectedSize < 0)
                    entry.expectedSize = looseSize;

                result.files.push_back(entry);
            }
        }

        // Archive processing, shared between data and patch
        // archives.
        size_t purgedHardFailures = 0;

        auto processArchive =
            [&](const std::string& archiveHash,
                long long expectedIndexSize,
                const std::string& logicalPrefix,
                size_t& completedCounter)
        {
            const std::string indexRelative =
                "cdn/data/" + hexPairPath(archiveHash) + ".index";
            const std::string indexPath = joinPath(
                options.outputDirectory, indexRelative);

            std::vector<std::string> indexUrls;

            for (size_t h = 0; h < hostBases.size(); ++h)
            {
                indexUrls.push_back(
                    hostBases[h] + "/data/" +
                    hexPairPath(archiveHash) + ".index");
            }

            ManifestFileEntry indexEntry;
            std::vector<DownloadAttempt> indexAttempts;
            std::vector<uint8_t> indexBytes;
            bool indexUsable = false;
            bool indexPurged = false;

            // Existing index: the authoritative check is the
            // structural chain (footer checksum + naming + per-block
            // MD5s). Index names are MD5(footer), NOT MD5(content).
            // The config-listed index size is advisory only: live
            // CDNs serve index revisions whose byte size differs
            // from archives-index-size (observed on Firestorm:
            // config says 135988, served and client-fetched file is
            // 131868 and structurally valid).
            if (pathExists(indexPath))
            {
                std::vector<uint8_t> content;

                if (readFileWhole(indexPath, content, error))
                {
                    ArchiveIndexInfo info;
                    std::string indexError;

                    if (parseAndVerifyArchiveIndex(
                            content, archiveHash, info, indexError))
                    {
                        indexEntry.logicalName =
                            logicalPrefix + "-index-" + archiveHash;
                        indexEntry.relativeOutputPath = indexRelative;
                        indexEntry.cdnUrl = indexUrls[0];
                        indexEntry.expectedSize = expectedIndexSize;
                        indexEntry.actualSize =
                            static_cast<long long>(content.size());
                        indexEntry.expectedChecksum = archiveHash;
                        indexEntry.actualChecksum = archiveHash;
                        indexEntry.verification =
                            VerificationLevel::IndexStructure;
                        indexEntry.status =
                            FileStatus::SkippedExisting;
                        indexBytes.swap(content);
                        indexUsable = true;
                    }
                    else if (options.verbose)
                    {
                        log << "  existing index " << archiveHash
                            << " failed validation (" << indexError
                            << "); re-downloading\n";
                    }
                }
            }

            if (!indexUsable)
            {
                indexEntry = ManifestFileEntry();
                std::vector<uint64_t> noFragments;

                const bool ok = downloadVerifiedFile(
                    indexUrls, indexPath, indexRelative,
                    logicalPrefix + "-index-" + archiveHash,
                    std::string(), -1,
                    ContentExpectation::StructuralIndex,
                    noFragments, httpOptions, options.verbose,
                    log, indexEntry, indexAttempts, indexPurged);

                // Indexes are not BLTE and the config-listed size is
                // advisory: StructuralIndex accepts any non-empty
                // transfer, then the authoritative structural
                // verification below decides whether the file is
                // kept.
                if (ok)
                {
                    std::vector<uint8_t> content;

                    if (readFileWhole(indexPath, content, error))
                    {
                        ArchiveIndexInfo info;
                        std::string indexError;

                        if (parseAndVerifyArchiveIndex(
                                content, archiveHash, info,
                                indexError))
                        {
                            indexEntry.verification =
                                VerificationLevel::IndexStructure;
                            indexEntry.expectedChecksum =
                                archiveHash;
                            indexEntry.actualChecksum = archiveHash;

                            if (expectedIndexSize >= 0 &&
                                static_cast<long long>(
                                    content.size()) !=
                                expectedIndexSize)
                            {
                                result.warnings.push_back(
                                    logicalPrefix + "-index-" +
                                    archiveHash +
                                    ": served size differs from "
                                    "the config-listed index size "
                                    "(advisory); structural "
                                    "verification is authoritative "
                                    "and passed");
                            }

                            indexBytes.swap(content);
                            indexUsable = true;
                            indexEntry.expectedSize =
                                expectedIndexSize;
                        }
                        else
                        {
                            indexEntry.status = FileStatus::Failed;
                            indexEntry.detail = indexError;
                            indexEntry.verification =
                                VerificationLevel::SizeOnly;
                            removeFileIfExists(indexPath, error);
                        }
                    }
                }
            }

            if (!indexUsable && indexPurged)
            {
                indexEntry.purgedFromCdn = true;
                indexEntry.detail =
                    "HTTP 404 on every candidate host/path - object "
                    "purged from this CDN";

                if (!options.allowMissing)
                    ++purgedHardFailures;
            }

            result.files.push_back(indexEntry);

            if (!indexUsable)
            {
                result.warnings.push_back(
                    logicalPrefix + " " + archiveHash +
                    ": index unavailable or invalid; archive data "
                    "not downloaded");
                return;
            }

            // Parse the index to obtain the exact archive size and
            // fragment offsets.
            ArchiveIndexInfo info;
            std::string indexError;

            if (!parseAndVerifyArchiveIndex(
                    indexBytes, archiveHash, info, indexError))
            {
                result.warnings.push_back(
                    logicalPrefix + " " + archiveHash +
                    ": index re-parse failed: " + indexError);
                return;
            }

            const long long expectedArchiveSize =
                static_cast<long long>(info.maximumFragmentEnd);

            const std::string archiveRelative =
                "cdn/data/" + hexPairPath(archiveHash);
            const std::string archivePath = joinPath(
                options.outputDirectory, archiveRelative);

            std::vector<std::string> archiveUrls;

            for (size_t h = 0; h < hostBases.size(); ++h)
            {
                archiveUrls.push_back(
                    hostBases[h] + "/data/" +
                    hexPairPath(archiveHash));
            }

            std::vector<uint64_t> fragmentOffsets;
            fragmentOffsets.reserve(info.entries.size());

            for (size_t e = 0; e < info.entries.size(); ++e)
                fragmentOffsets.push_back(
                    info.entries[e].archiveOffset);

            ManifestFileEntry archiveEntry;

            const long long existingArchiveSize =
                fileSize(archivePath);

            if (existingArchiveSize == expectedArchiveSize)
            {
                archiveEntry.logicalName =
                    logicalPrefix + "-" + archiveHash;
                archiveEntry.relativeOutputPath = archiveRelative;
                archiveEntry.cdnUrl = archiveUrls[0];
                archiveEntry.expectedSize = expectedArchiveSize;
                archiveEntry.actualSize = existingArchiveSize;
                archiveEntry.verification =
                    VerificationLevel::SizeOnly;
                archiveEntry.status = FileStatus::SkippedExisting;
                archiveEntry.detail =
                    "existing file size matches the index-derived "
                    "archive size; fragment magics not re-checked";
                result.files.push_back(archiveEntry);
                completedCounter += 1;
                return;
            }

            std::vector<DownloadAttempt> archiveAttempts;
            bool archivePurged = false;

            const bool archiveOk = downloadVerifiedFile(
                archiveUrls, archivePath, archiveRelative,
                logicalPrefix + "-" + archiveHash, std::string(),
                expectedArchiveSize,
                ContentExpectation::ArchiveData,
                fragmentOffsets, httpOptions, options.verbose,
                log, archiveEntry, archiveAttempts, archivePurged);

            if (!archiveOk && archivePurged)
            {
                archiveEntry.purgedFromCdn = true;
                archiveEntry.detail =
                    "HTTP 404 on every candidate host/path - object "
                    "purged from this CDN";

                if (!options.allowMissing)
                    ++purgedHardFailures;

                result.warnings.push_back(
                    logicalPrefix + " " + archiveHash +
                    " is not available on the CDN (purged)");
            }

            result.files.push_back(archiveEntry);

            if (archiveOk)
                completedCounter += 1;
        };

        for (size_t i = 0; i < plannedArchives; ++i)
        {
            long long expectedIndexSize = -1;

            if (i < result.cdnConfig.archiveIndexSizes.size())
            {
                expectedIndexSize = static_cast<long long>(
                    result.cdnConfig.archiveIndexSizes[i]);
            }

            processArchive(
                result.cdnConfig.archives[i],
                expectedIndexSize,
                "archive",
                result.summary.archiveCountCompleted);
        }

        for (size_t i = 0; i < plannedPatchArchives; ++i)
        {
            long long expectedIndexSize = -1;

            if (i < result.cdnConfig.patchArchiveIndexSizes.size())
            {
                expectedIndexSize = static_cast<long long>(
                    result.cdnConfig.patchArchiveIndexSizes[i]);
            }

            processArchive(
                result.cdnConfig.patchArchives[i],
                expectedIndexSize,
                "patch-archive",
                result.summary.patchArchiveCountCompleted);
        }

        // ---------------------------------------------------------
        // Step 8: exit code.
        // ---------------------------------------------------------
        result.exitCode = 0;

        for (size_t i = 0; i < result.files.size(); ++i)
        {
            // Objects purged from the CDN are recorded and warned
            // about; requested archives/indices that were purged
            // only fail the session without --allow-missing.
            if (result.files[i].status == FileStatus::Failed &&
                !result.files[i].purgedFromCdn)
            {
                result.exitCode = 1;
                break;
            }
        }

        if (purgedHardFailures > 0)
            result.exitCode = 1;

        if (result.buildConfig.valid == false && !options.dryRun)
            result.exitCode = 1;

        return true;
    }
}
