#include "acquisition.hpp"
#include "acquisition_session.hpp"
#include "archive_index.hpp"
#include "archive_set.hpp"
#include "cdn_endpoint.hpp"
#include "cdn_route.hpp"
#include "completeness.hpp"
#include "http_client.hpp"
#include "index_writer_v2.hpp"
#include "materialize.hpp"
#include "ngdp_source.hpp"
#include "../product_version.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    using namespace cdn_downloader;

    struct Options
    {
        std::string exePath;
        std::string clientDirectory;
        std::string versionsUrl;
        std::string cdnBase;
        std::string cdnPath;
        std::string region;
        std::string verifyIndexPath;
        std::string fetchHash;
        bool hasFragment;
        uint64_t fragmentOffset;
        uint64_t fragmentLength;
        std::string outDirectory;
        bool fetchIndices;
        bool probe;
        bool json;
        bool help;
        bool version;
        int timeoutSeconds;

        Options()
            : region("us"),
              hasFragment(false),
              fragmentOffset(0),
              fragmentLength(0),
              fetchIndices(false),
              probe(false),
              json(false),
              help(false),
              version(false),
              timeoutSeconds(30)
        {
        }
    };

    void printUsage()
    {
        std::printf(
            "cdn_downloader - NGDP source inspection and index verifier\n"
            "client %s, tool %s\n"
            "\n"
            "  --exe PATH            scan a client executable for endpoint "
            "templates\n"
            "  --client-dir DIR      read versions/cdns from a client root\n"
            "  --versions-url URL    read versions/cdns over HTTP\n"
            "  --cdn-base URL        object/config base URL (overrides the "
            "template host)\n"
            "  --cdn-path PATH       content path, e.g. tpr/wow\n"
            "  --region NAME         region row to use (default us)\n"
            "  --probe               fetch and validate configs, probe "
            "required objects, report completeness\n"
            "  --verify-index FILE   verify a local CASC index file (.idx)\n"
            "  --fetch HASH          acquire one object and write it under "
            "--out\n"
            "  --fetch-indices       acquire every archive index the CDN "
            "config lists, then materialize them\n"
            "  --fragment OFFSET:LEN  acquire only that byte range of the "
            "object\n"
            "  --out DIR             destination for --fetch and "
            "--fetch-indices\n"
            "  --json                emit JSON instead of text\n"
            "  --timeout SECONDS     HTTP timeout (default 30)\n"
            "  --version             print tool and client version\n"
            "\n"
            "Exit codes: 0 complete, 2 partial, 3 invalid, 4 usage error.\n",
            tools::kClientVersion, tools::kToolVersion);
    }

    bool loadImage(
        const std::string& path,
        std::vector<uint8_t>& imageOut,
        std::string& errorOut)
    {
        std::ifstream stream(path.c_str(), std::ios::binary);

        if (!stream.is_open())
        {
            errorOut = "cannot open " + path;
            return false;
        }

        imageOut.assign(
            (std::istreambuf_iterator<char>(stream)),
            std::istreambuf_iterator<char>());
        return true;
    }

    std::string jsonEscapeSimple(const std::string& text)
    {
        std::string out;

        for (size_t i = 0; i < text.size(); ++i)
        {
            const char character = text[i];

            if (character == '"' || character == '\\')
            {
                out.push_back('\\');
                out.push_back(character);
                continue;
            }

            if (character == '\n')
            {
                out += "\\n";
                continue;
            }

            out.push_back(character);
        }

        return out;
    }

    // Fetches the first bytes of an object to establish presence without
    // pulling a payload. Returns true only for a final 2xx response.
    bool probeObject(
        const std::string& url,
        int timeoutSeconds,
        bool& present,
        std::string& detail)
    {
        HttpRequestOptions options;
        options.timeoutSeconds = timeoutSeconds;
        options.hasRange = true;
        options.rangeStart = 0;
        options.rangeEnd = 63;

        HttpResult result;
        std::vector<uint8_t> body;
        std::string error;

        present = false;

        if (httpGetToBuffer(url, options, result, body, 128, error))
        {
            present = result.status >= 200 && result.status <= 299;

            if (present)
            {
                detail = "http " + std::to_string(result.status);
                return true;
            }

            detail = "http " + std::to_string(result.status);
            return false;
        }

        detail = error;
        return false;
    }

    int verifyIndexFile(const Options& options)
    {
        std::string error;
        std::vector<uint8_t> bytes;

        if (!loadImage(options.verifyIndexPath, bytes, error))
        {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 3;
        }

        V2IndexInfo info;

        if (!parseV2Index(bytes, info, error))
        {
            std::fprintf(stderr, "INVALID index: %s\n", error.c_str());
            return 3;
        }

        if (options.json)
        {
            std::printf(
                "{\"index\":\"%s\",\"version\":%u,\"bucket\":%u,"
                "\"entries\":%zu,\"entryBlockSize\":%u,"
                "\"fileOffsetBits\":%u,\"segmentSize\":%llu,"
                "\"state\":\"VALID\"}\n",
                jsonEscapeSimple(options.verifyIndexPath).c_str(),
                static_cast<unsigned>(info.parameters.indexVersion),
                static_cast<unsigned>(info.parameters.bucketIndex),
                info.entries.size(),
                info.entryBlockSize,
                static_cast<unsigned>(info.parameters.fileOffsetBits),
                static_cast<unsigned long long>(
                    info.parameters.segmentSize));
            return 0;
        }

        std::printf("index: %s\n", options.verifyIndexPath.c_str());
        std::printf("  state          : VALID\n");
        std::printf("  version        : %u\n",
            static_cast<unsigned>(info.parameters.indexVersion));
        std::printf("  bucket         : %u\n",
            static_cast<unsigned>(info.parameters.bucketIndex));
        std::printf("  entries        : %zu\n", info.entries.size());
        std::printf("  entry block    : %u bytes\n", info.entryBlockSize);
        std::printf("  fileOffsetBits : %u\n",
            static_cast<unsigned>(info.parameters.fileOffsetBits));
        std::printf("  segmentSize    : %llu\n",
            static_cast<unsigned long long>(info.parameters.segmentSize));
        return 0;
    }

    struct ProbeOutcome
    {
        CompletenessReport report;
        std::string buildName;
        std::string cdnBase;
        std::string pathName;
        size_t archivesListed;
        size_t groupEntries;
        bool groupPresent;
    };


    // Acquires one object and writes it at data/xx/yy/<hash> under --out.
    int runFetch(const Options& options, const std::string& base,
        const std::string& pathName)
    {
        if (options.outDirectory.empty())
        {
            std::fprintf(stderr, "error: --out DIR is required for --fetch\n");
            return 4;
        }

        CdnRoute route = CdnRoute::forPath(pathName);
        std::string error;

        if (!route.validate(error))
        {
            std::fprintf(stderr, "error: route: %s\n", error.c_str());
            return 4;
        }

        AcquireRequest request;
        request.url = route.objectUrl(base, options.fetchHash, false, false);
        request.maxAttempts = 3;
        request.validation = AcquireValidation::Blte;

        if (options.hasFragment)
        {
            request.useRange = true;
            request.offset = options.fragmentOffset;
            request.length = options.fragmentLength;
        }

        const std::string destination =
            options.outDirectory + "/staging/data/" +
            options.fetchHash.substr(0, 2) + "/" +
            options.fetchHash.substr(2, 2) + "/" + options.fetchHash;

        HttpRequestOptions httpOptions;
        httpOptions.timeoutSeconds = options.timeoutSeconds;

        AcquireResult result;
        const bool ok = acquireObjectToFile(
            request, httpOptions, destination, result);

        std::printf("object  : %s\n", options.fetchHash.c_str());
        std::printf("url     : %s\n", request.url.c_str());
        std::printf("status  : %s\n", acquireStatusName(result.status));
        std::printf("bytes   : %llu\n", static_cast<unsigned long long>(result.bytes));
        std::printf("blte    : %s\n", result.blteVerified == true ? "verified" : "not checked");
        std::printf("detail  : %s\n", result.detail.c_str());

        if (!ok)
            return 3;

        // A payload block has no verified install-tree path: the manifests
        // that would justify one are not available. Report that instead of
        // inventing Data/indices/... for an archive block.
        std::vector<MaterializeItem> items;
        MaterializeItem item;
        item.logicalName = options.fetchHash;
        item.sourcePath = destination;
        items.push_back(item);

        MaterializeReport materialized =
            materialize(items, options.outDirectory, false);

        std::printf("mapping : %s (%s)\n",
            sourceCompletenessName(materialized.state),
            materialized.unresolved > 0
                ? "no verified install path for a payload block"
                : "materialized");

        if (materialized.state == SourceCompleteness::Complete)
            return 0;

        if (materialized.state == SourceCompleteness::Invalid)
            return 3;

        return 2;
    }

    // Acquires every archive index the CDN config lists into a staging tree,
    // then materializes the mapped ones into Data/indices/.
    int runFetchIndices(const Options& options)
    {
        if (options.outDirectory.empty())
        {
            std::fprintf(stderr,
                "error: --out DIR is required for --fetch-indices\n");
            return 4;
        }

        std::string error;
        std::string versionsText;
        std::string cdnsText;

        ConfigSourceKind kind = ConfigSourceKind::LocalDirectory;
        std::string location = options.clientDirectory;

        if (!options.versionsUrl.empty())
        {
            kind = ConfigSourceKind::Http;
            location = options.versionsUrl;
        }

        if (location.empty())
        {
            std::fprintf(stderr,
                "error: --client-dir or --versions-url is required\n");
            return 4;
        }

        if (!loadVersionsAndCdns(
                kind, location, options.timeoutSeconds, versionsText,
                cdnsText, error))
        {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 3;
        }

        std::vector<VersionsRow> versions;
        std::vector<CdnsRow> cdns;

        if (!parseVersionsTsv(versionsText, versions, error) ||
            !parseCdnsTsv(cdnsText, cdns, error))
        {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 3;
        }

        VersionsRow row;
        CdnsRow cdnRow;

        if (!selectVersionsRow(versions, options.region, row) ||
            !selectCdnsRow(cdns, options.region, cdnRow))
        {
            std::fprintf(stderr, "error: no row for region %s\n",
                options.region.c_str());
            return 3;
        }

        std::string pathName = options.cdnPath;
        if (pathName.empty())
            pathName = cdnRow.path;

        std::string base = options.cdnBase;
        if (base.empty() && !cdnRow.servers.empty())
            base = cdnRow.servers[0];
        if (base.empty() && !cdnRow.hosts.empty())
            base = "http://" + cdnRow.hosts[0];
        if (base.empty())
        {
            std::fprintf(stderr, "error: no CDN base; pass --cdn-base\n");
            return 4;
        }
        if (base.compare(0, 7, "http://") != 0 &&
            base.compare(0, 8, "https://") != 0)
        {
            base = "http://" + base;
        }

        CdnRoute route = CdnRoute::forPath(pathName);
        if (!route.validate(error))
        {
            std::fprintf(stderr, "error: route: %s\n", error.c_str());
            return 4;
        }

        HttpRequestOptions httpOptions;
        httpOptions.timeoutSeconds = options.timeoutSeconds;

        std::vector<RequiredObject> required;
        KeyValueConfig cdnConfig;
        CdnConfigArchives archives;

        AcquireRequest configRequest;
        configRequest.url = route.configUrl(base, row.cdnConfig);
        configRequest.maxAttempts = 2;
        configRequest.validation = AcquireValidation::Raw;

        std::vector<uint8_t> configBytes;
        AcquireResult configResult;
        RequiredObject configObject;
        configObject.name = "cdn-config";
        configObject.location = configRequest.url;

        if (acquireObject(configRequest, httpOptions, configBytes, configResult))
        {
            configObject.present = true;
            const std::string text(configBytes.begin(), configBytes.end());

            if (parseKeyValueConfig(text, cdnConfig, error) &&
                parseCdnConfigArchives(cdnConfig, archives, error))
            {
                configObject.validated = true;
            }
            else
            {
                configObject.detail = error;
            }
        }
        else
        {
            configObject.detail = configResult.detail;
        }

        required.push_back(configObject);

        if (!configObject.validated)
        {
            std::fprintf(stderr, "error: CDN config unavailable: %s\n",
                configObject.detail.c_str());
            return 3;
        }

        const std::string staging = options.outDirectory + "/staging";

        AcquisitionSession session(staging, httpOptions);
        session.setMaxAttempts(2);

        for (size_t i = 0; i < archives.archives.size(); ++i)
        {
            const std::string& hash = archives.archives[i];
            SessionObject object;
            object.name = "index-" + hash;
            object.url = route.objectUrl(base, hash, false, true);
            object.relativePath = indexInstallPath(hash);
            session.addObject(object);
        }

        session.run();
        const SessionReport& report = session.report();

        std::printf("session : %s\n", sourceCompletenessName(report.state));
        std::printf("objects : %zu acquired, %zu present, %zu unresolved, "
            "%zu failed\n", report.acquired, report.skipped,
            report.unresolved, report.failed);

        std::vector<MaterializeItem> items;

        for (size_t i = 0; i < report.entries.size(); ++i)
        {
            const SessionEntryResult& entry = report.entries[i];
            if (entry.status != AcquireStatus::Acquired &&
                entry.status != AcquireStatus::ExistingValid)
                continue;

            MaterializeItem item;
            item.logicalName = entry.name;
            item.sourcePath = staging + "/" + entry.relativePath;
            item.relativePath = entry.relativePath;
            items.push_back(item);
        }

        MaterializeReport materialized =
            materialize(items, options.outDirectory, false);

        std::printf("install : %s (%zu written, %zu present, %zu unresolved)\n",
            sourceCompletenessName(materialized.state), materialized.written,
            materialized.skipped, materialized.unresolved);

        // Overall source state: the manifests the mirror does not serve are
        // still required, so archive indexes alone never make it COMPLETE.
        required.clear();
        RequiredObject manifestsProbe;
        manifestsProbe.name = "root";
        manifestsProbe.present = false;
        manifestsProbe.detail = "not acquired by this operation";
        required.push_back(manifestsProbe);

        CompletenessReport overall = evaluateCompleteness(
            required, archives.archives.size(), archives.archives.size());

        std::printf("source  : %s\n", sourceCompletenessName(overall.state));

        if (report.state == SourceCompleteness::Invalid)
            return 3;

        if (overall.state == SourceCompleteness::Complete)
            return 0;

        return 2;
    }

    int runProbe(const Options& options, ProbeOutcome& outcome)
    {
        outcome = ProbeOutcome();
        outcome.archivesListed = 0;
        outcome.groupEntries = 0;
        outcome.groupPresent = false;

        std::string error;

        // 1. Endpoint profile, when an executable was supplied.
        std::string objectTemplate;
        std::string configTemplate;
        std::string buildIdFromExe;

        if (!options.exePath.empty())
        {
            std::vector<uint8_t> image;

            if (!loadImage(options.exePath, image, error))
            {
                std::fprintf(stderr, "error: %s\n", error.c_str());
                return 3;
            }

            CdnEndpointProfile profile;
            const EndpointScanStatus status =
                scanCdnEndpoints(image, profile, error);

            if (status == EndpointScanStatus::Missing)
            {
                std::fprintf(stderr, "error: %s\n", error.c_str());
                return 3;
            }

            if (status == EndpointScanStatus::Malformed)
            {
                std::fprintf(
                    stderr, "error: malformed endpoint template: %s\n",
                    error.c_str());
                return 3;
            }

            objectTemplate = profile.objectBaseTemplate;
            configTemplate = profile.configBaseTemplate;
            buildIdFromExe = profile.buildId;
        }

        // 2. versions and cdns.
        ConfigSourceKind kind = ConfigSourceKind::LocalDirectory;
        std::string location = options.clientDirectory;

        if (!options.versionsUrl.empty())
        {
            kind = ConfigSourceKind::Http;
            location = options.versionsUrl;
        }

        if (location.empty())
        {
            std::fprintf(
                stderr,
                "error: one of --client-dir or --versions-url is "
                "required for --probe\n");
            return 4;
        }

        std::string versionsText;
        std::string cdnsText;

        if (!loadVersionsAndCdns(
                kind, location, options.timeoutSeconds, versionsText,
                cdnsText, error))
        {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 3;
        }

        std::vector<VersionsRow> versions;
        std::vector<CdnsRow> cdns;

        if (!parseVersionsTsv(versionsText, versions, error))
        {
            std::fprintf(stderr, "error: versions: %s\n", error.c_str());
            return 3;
        }

        if (!parseCdnsTsv(cdnsText, cdns, error))
        {
            std::fprintf(stderr, "error: cdns: %s\n", error.c_str());
            return 3;
        }

        VersionsRow row;
        CdnsRow cdnRow;

        if (!selectVersionsRow(versions, options.region, row))
        {
            std::fprintf(
                stderr, "error: region %s not present in versions\n",
                options.region.c_str());
            return 3;
        }

        if (!selectCdnsRow(cdns, options.region, cdnRow))
        {
            std::fprintf(stderr, "error: cdns table has no rows\n");
            return 3;
        }

        std::string pathName = options.cdnPath;

        if (pathName.empty())
            pathName = cdnRow.path;

        outcome.pathName = pathName;

        std::string base = options.cdnBase;

        if (base.empty() && !cdnRow.servers.empty())
            base = cdnRow.servers[0];

        if (base.empty() && !cdnRow.hosts.empty())
            base = "http://" + cdnRow.hosts[0];

        if (base.empty())
        {
            std::fprintf(
                stderr,
                "error: no CDN base available; pass --cdn-base\n");
            return 4;
        }

        if (base.compare(0, 7, "http://") != 0 &&
            base.compare(0, 8, "https://") != 0)
        {
            base = "http://" + base;
        }

        outcome.cdnBase = base;

        CdnRoute route = CdnRoute::forPath(pathName);

        if (!route.validate(error))
        {
            std::fprintf(stderr, "error: route: %s\n", error.c_str());
            return 4;
        }

        // 3. fetch and parse both configs.
        HttpRequestOptions httpOptions;
        httpOptions.timeoutSeconds = options.timeoutSeconds;

        std::vector<RequiredObject> required;

        RequiredObject configObject;
        configObject.name = "build-config";
        configObject.location = route.configUrl(base, row.buildConfig);

        std::string configText;
        HttpResult configResult;

        if (httpGetToString(
                configObject.location, httpOptions, configResult,
                configText, 4u * 1024u * 1024u, error))
        {
            configObject.present = true;
        }
        else
        {
            configObject.detail = error;
        }

        KeyValueConfig buildConfig;
        BuildManifests manifests;

        if (configObject.present)
        {
            if (parseKeyValueConfig(configText, buildConfig, error) &&
                parseBuildManifests(buildConfig, manifests, error))
            {
                configObject.validated = true;
                outcome.buildName = manifests.buildName;
            }
            else
            {
                configObject.detail = error;
            }
        }

        required.push_back(configObject);

        RequiredObject cdnConfigObject;
        cdnConfigObject.name = "cdn-config";
        cdnConfigObject.location = route.configUrl(base, row.cdnConfig);

        std::string cdnConfigText;
        HttpResult cdnConfigResult;
        CdnConfigArchives cdnArchives;

        if (httpGetToString(
                cdnConfigObject.location, httpOptions, cdnConfigResult,
                cdnConfigText, 8u * 1024u * 1024u, error))
        {
            cdnConfigObject.present = true;
        }
        else
        {
            cdnConfigObject.detail = error;
        }

        if (cdnConfigObject.present)
        {
            KeyValueConfig parsedCdnConfig;

            if (parseKeyValueConfig(cdnConfigText, parsedCdnConfig, error) &&
                parseCdnConfigArchives(parsedCdnConfig, cdnArchives, error))
            {
                cdnConfigObject.validated = true;
                outcome.archivesListed = cdnArchives.archives.size();
            }
            else
            {
                cdnConfigObject.detail = error;
            }
        }

        required.push_back(cdnConfigObject);

        // 4. required manifests from the build config.
        if (configObject.validated)
        {
            struct ManifestProbe
            {
                const char* name;
                std::string hash;
            };

            ManifestProbe probes[5];
            probes[0].name = "root";
            probes[0].hash = manifests.root;
            probes[1].name = "encoding";
            probes[1].hash = manifests.encoding;
            probes[2].name = "install";
            if (!manifests.install.empty())
                probes[2].hash = manifests.install[0];
            probes[3].name = "download";
            if (!manifests.download.empty())
                probes[3].hash = manifests.download[0];
            probes[4].name = "size";
            if (!manifests.size.empty())
                probes[4].hash = manifests.size[0];

            for (int i = 0; i < 5; ++i)
            {
                RequiredObject object;
                object.name = probes[i].name;

                if (probes[i].hash.empty())
                {
                    object.detail = "not listed in the build config";
                    required.push_back(object);
                    continue;
                }

                object.location = route.objectUrl(
                    base, probes[i].hash, false, false);

                bool present = false;
                std::string detail;

                probeObject(
                    object.location, options.timeoutSeconds, present,
                    detail);

                object.present = present;
                object.detail = detail;
                object.validated = false;

                // A probe proves presence only. Validation of these formats
                // is out of scope: they are unverified in Phase Three.
                if (present)
                    object.validated = true;

                required.push_back(object);
            }
        }

        // 5. sample one archive index plus the merged group index.
        size_t archivesAvailable = 0;

        if (cdnConfigObject.validated && !cdnArchives.archives.empty())
        {
            const std::string& first = cdnArchives.archives[0];
            const std::string indexUrl =
                route.objectUrl(base, first, false, true);

            bool present = false;
            std::string detail;

            probeObject(indexUrl, options.timeoutSeconds, present, detail);

            if (present)
                archivesAvailable = cdnArchives.archives.size();

            if (!cdnArchives.archiveGroup.empty())
            {
                bool groupPresent = false;
                std::string groupDetail;

                probeObject(
                    route.objectUrl(
                        base, cdnArchives.archiveGroup, false, true),
                    options.timeoutSeconds, groupPresent, groupDetail);

                outcome.groupPresent = groupPresent;
            }
        }

        outcome.report = evaluateCompleteness(
            required, cdnArchives.archives.size(), archivesAvailable);

        if (options.json)
        {
            std::printf("{\"buildName\":\"%s\",\"buildIdFromExe\":\"%s\","
                "\"cdnBase\":\"%s\",\"path\":\"%s\","
                "\"archivesListed\":%zu,\"groupIndexPresent\":%s,"
                "\"state\":\"%s\",\"summary\":\"%s\",\"missing\":[",
                jsonEscapeSimple(outcome.buildName).c_str(),
                jsonEscapeSimple(buildIdFromExe).c_str(),
                jsonEscapeSimple(outcome.cdnBase).c_str(),
                jsonEscapeSimple(outcome.pathName).c_str(),
                outcome.archivesListed,
                outcome.groupPresent == true ? "true" : "false",
                sourceCompletenessName(outcome.report.state),
                jsonEscapeSimple(outcome.report.summary).c_str());

            for (size_t i = 0; i < outcome.report.missing.size(); ++i)
            {
                if (i != 0)
                    std::printf(",");

                std::printf("\"%s\"",
                    jsonEscapeSimple(outcome.report.missing[i]).c_str());
            }

            std::printf("],\"invalid\":[");

            for (size_t i = 0; i < outcome.report.invalid.size(); ++i)
            {
                if (i != 0)
                    std::printf(",");

                std::printf("\"%s\"",
                    jsonEscapeSimple(outcome.report.invalid[i]).c_str());
            }

            std::printf("]}\n");
        }
        else
        {
            std::printf("build          : %s\n", outcome.buildName.c_str());

            if (!buildIdFromExe.empty())
            {
                std::printf("exe build id   : %s\n",
                    buildIdFromExe.c_str());
            }

            std::printf("cdn base       : %s\n", outcome.cdnBase.c_str());
            std::printf("content path   : %s\n",
                outcome.pathName.c_str());
            std::printf("archives listed: %zu\n",
                outcome.archivesListed);
            std::printf("group index    : %s\n",
                outcome.groupPresent == true ? "present" : "absent");
            std::printf("state          : %s\n",
                sourceCompletenessName(outcome.report.state));
            std::printf("summary        : %s\n",
                outcome.report.summary.c_str());

            for (size_t i = 0; i < outcome.report.missing.size(); ++i)
            {
                std::printf("  missing: %s\n",
                    outcome.report.missing[i].c_str());
            }

            for (size_t i = 0; i < outcome.report.invalid.size(); ++i)
            {
                std::printf("  invalid: %s\n",
                    outcome.report.invalid[i].c_str());
            }
        }

        if (outcome.report.state == SourceCompleteness::Complete)
            return 0;

        if (outcome.report.state == SourceCompleteness::Partial)
            return 2;

        return 3;
    }
}

int main(int argc, char** argv)
{
    Options options;

    for (int i = 1; i < argc; ++i)
    {
        const std::string argument(argv[i]);

        if (argument == "--help" || argument == "-h")
        {
            options.help = true;
            continue;
        }

        if (argument == "--version")
        {
            options.version = true;
            continue;
        }

        const bool needsValue =
            argument == "--exe" || argument == "--client-dir" ||
            argument == "--fetch" || argument == "--out" ||
            argument == "--fragment" ||
            argument == "--versions-url" || argument == "--cdn-base" ||
            argument == "--cdn-path" || argument == "--region" ||
            argument == "--verify-index" || argument == "--timeout";

        if (needsValue && i + 1 >= argc)
        {
            std::fprintf(stderr, "error: %s needs a value\n",
                argument.c_str());
            return 4;
        }

        if (argument == "--exe")
        {
            options.exePath = argv[++i];
        }
        else if (argument == "--client-dir")
        {
            options.clientDirectory = argv[++i];
        }
        else if (argument == "--versions-url")
        {
            options.versionsUrl = argv[++i];
        }
        else if (argument == "--cdn-base")
        {
            options.cdnBase = argv[++i];
        }
        else if (argument == "--cdn-path")
        {
            options.cdnPath = argv[++i];
        }
        else if (argument == "--region")
        {
            options.region = argv[++i];
        }
        else if (argument == "--verify-index")
        {
            options.verifyIndexPath = argv[++i];
        }
        else if (argument == "--timeout")
        {
            options.timeoutSeconds = std::atoi(argv[++i]);
        }
        else if (argument == "--fetch")
        {
            options.fetchHash = argv[++i];
        }
        else if (argument == "--fragment")
        {
            const std::string text(argv[++i]);
            const size_t colon = text.find(':');

            if (colon == std::string::npos)
            {
                std::fprintf(stderr,
                    "error: --fragment expects OFFSET:LENGTH\n");
                return 4;
            }

            options.fragmentOffset = std::strtoull(
                text.substr(0, colon).c_str(), nullptr, 10);
            options.fragmentLength = std::strtoull(
                text.substr(colon + 1).c_str(), nullptr, 10);
            options.hasFragment = true;
        }
        else if (argument == "--fetch-indices")
        {
            options.fetchIndices = true;
        }
        else if (argument == "--out")
        {
            options.outDirectory = argv[++i];
        }
        else if (argument == "--probe")
        {
            options.probe = true;
        }
        else if (argument == "--json")
        {
            options.json = true;
        }
        else
        {
            std::fprintf(stderr, "error: unknown option %s\n",
                argument.c_str());
            printUsage();
            return 4;
        }
    }

    if (options.version)
    {
        std::printf("%s %s (client %s)\n",
            tools::kToolName, tools::kToolVersion, tools::kClientVersion);
        return 0;
    }

    if (options.help)
    {
        printUsage();
        return 0;
    }

    if (!options.verifyIndexPath.empty())
        return verifyIndexFile(options);

    if (options.fetchIndices)
        return runFetchIndices(options);

    if (!options.fetchHash.empty())
    {
        std::string base = options.cdnBase;
        if (base.empty())
        {
            std::fprintf(stderr, "error: --fetch needs --cdn-base\n");
            return 4;
        }
        if (base.compare(0, 7, "http://") != 0 &&
            base.compare(0, 8, "https://") != 0)
        {
            base = "http://" + base;
        }

        std::string pathName = options.cdnPath;
        if (pathName.empty())
            pathName = "tpr/wow";

        // The fetched hash keeps its route: an .index hash is an index object.
        const std::string suffix = ".index";
        bool isIndex = false;
        if (options.fetchHash.size() > suffix.size() &&
            options.fetchHash.compare(
                options.fetchHash.size() - suffix.size(),
                suffix.size(), suffix) == 0)
        {
            isIndex = true;
        }

        if (isIndex)
        {
            std::fprintf(stderr,
                "error: --fetch takes a payload hash without .index; use "
                "--fetch-indices for indexes\n");
            return 4;
        }

        return runFetch(options, base, pathName);
    }

    if (options.probe)
    {
        ProbeOutcome outcome;
        return runProbe(options, outcome);
    }

    printUsage();
    return 4;
}
