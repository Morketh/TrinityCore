#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cdn_downloader
{
    // Where the versions and cdns tables come from. 11.x clients ship them in
    // the client root; 8.x clients fetched them from discovery URLs. The
    // table format is identical, so both sources share one parser.
    enum class ConfigSourceKind
    {
        LocalDirectory,
        Http
    };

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

    struct CdnsRow
    {
        std::string name;
        std::string path;
        std::vector<std::string> hosts;
        std::vector<std::string> servers;
        std::string configPath;
    };

    // Reads versions and cdns from a directory (LocalDirectory: `location` is
    // the client root) or over HTTP (Http: `location` is the versions URL; the
    // cdns URL is derived by replacing the last path segment).
    bool loadVersionsAndCdns(
        ConfigSourceKind kind,
        const std::string& location,
        int timeoutSeconds,
        std::string& versionsTextOut,
        std::string& cdnsTextOut,
        std::string& errorOut);

    // Header-driven TSV parsing: columns are located by name, so a build whose
    // table has extra columns (ProductConfig after 8.3.7) parses unchanged.
    bool parseVersionsTsv(
        const std::string& text,
        std::vector<VersionsRow>& rowsOut,
        std::string& errorOut);

    bool parseCdnsTsv(
        const std::string& text,
        std::vector<CdnsRow>& rowsOut,
        std::string& errorOut);

    // First row whose region matches, or false when the region is absent.
    bool selectVersionsRow(
        const std::vector<VersionsRow>& rows,
        const std::string& region,
        VersionsRow& rowOut);

    // First cdns row whose name matches; falls back to the first row.
    bool selectCdnsRow(
        const std::vector<CdnsRow>& rows,
        const std::string& name,
        CdnsRow& rowOut);

    // "# Name Configuration" style key = value files (build and CDN configs).
    struct KeyValueConfig
    {
        std::vector<std::string> keys;
        std::vector<std::vector<std::string> > values;

        bool has(const std::string& key) const;
        std::string first(const std::string& key) const;
        std::vector<std::string> all(const std::string& key) const;
    };

    bool parseKeyValueConfig(
        const std::string& text,
        KeyValueConfig& configOut,
        std::string& errorOut);

    // The archive inventory carried by a CDN config body.
    struct CdnConfigArchives
    {
        std::vector<std::string> archives;
        std::vector<std::string> patchArchives;
        std::string archiveGroup;
        std::string patchArchiveGroup;
        std::string fileIndex;
        std::string patchFileIndex;
        std::vector<uint64_t> archiveIndexSizes;
        std::vector<uint64_t> patchArchiveIndexSizes;
    };

    bool parseCdnConfigArchives(
        const KeyValueConfig& config,
        CdnConfigArchives& archivesOut,
        std::string& errorOut);

    // Manifest keys of a build config; empty entries mean the key is absent.
    struct BuildManifests
    {
        std::string root;
        std::string encoding;
        std::vector<std::string> install;
        std::vector<std::string> download;
        std::vector<std::string> size;
        std::string buildName;
        std::string buildUid;
        std::string buildProduct;
        size_t vfsEntries;
    };

    bool parseBuildManifests(
        const KeyValueConfig& config,
        BuildManifests& manifestsOut,
        std::string& errorOut);
}
