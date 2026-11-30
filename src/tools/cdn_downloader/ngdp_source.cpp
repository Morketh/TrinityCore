#include "ngdp_source.hpp"

#include "http_client.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace cdn_downloader
{
    namespace
    {
        std::vector<std::string> split(
            const std::string& text,
            char separator)
        {
            std::vector<std::string> parts;
            std::string current;

            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] == separator)
                {
                    parts.push_back(current);
                    current.clear();
                    continue;
                }

                current.push_back(text[i]);
            }

            parts.push_back(current);
            return parts;
        }

        std::vector<std::string> splitWhitespace(const std::string& text)
        {
            std::vector<std::string> parts;
            std::string current;

            for (size_t i = 0; i < text.size(); ++i)
            {
                const char character = text[i];

                if (character == ' ' || character == '\t')
                {
                    if (!current.empty())
                    {
                        parts.push_back(current);
                        current.clear();
                    }

                    continue;
                }

                current.push_back(character);
            }

            if (!current.empty())
                parts.push_back(current);

            return parts;
        }

        std::string trim(const std::string& text)
        {
            size_t begin = 0;
            size_t end = text.size();

            while (begin < end &&
                (text[begin] == ' ' || text[begin] == '\t' ||
                    text[begin] == '\r' || text[begin] == '\n'))
            {
                ++begin;
            }

            while (end > begin &&
                (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                    text[end - 1] == '\r' || text[end - 1] == '\n'))
            {
                --end;
            }

            return text.substr(begin, end - begin);
        }

        // "BuildConfig!HEX:16" -> "BuildConfig"
        std::string columnName(const std::string& field)
        {
            const size_t marker = field.find('!');

            if (marker == std::string::npos)
                return trim(field);

            return trim(field.substr(0, marker));
        }

        bool readWholeFile(
            const std::string& path,
            std::string& textOut,
            std::string& errorOut)
        {
            std::ifstream stream(path.c_str(), std::ios::binary);

            if (!stream.is_open())
            {
                errorOut = "cannot open " + path;
                return false;
            }

            std::ostringstream buffer;
            buffer << stream.rdbuf();
            textOut = buffer.str();

            if (stream.bad())
            {
                errorOut = "cannot read " + path;
                return false;
            }

            return true;
        }

        bool parseUnsignedList(
            const std::vector<std::string>& values,
            std::vector<uint64_t>& out,
            std::string& errorOut)
        {
            out.clear();
            out.reserve(values.size());

            for (size_t i = 0; i < values.size(); ++i)
            {
                const std::string& text = values[i];

                if (text.empty())
                {
                    errorOut = "empty numeric config value";
                    return false;
                }

                char* end = nullptr;
                const unsigned long long value =
                    std::strtoull(text.c_str(), &end, 10);

                if (end == nullptr || *end != '\0')
                {
                    errorOut = "non-numeric config value: " + text;
                    return false;
                }

                out.push_back(static_cast<uint64_t>(value));
            }

            return true;
        }
    }

    bool KeyValueConfig::has(const std::string& key) const
    {
        for (size_t i = 0; i < keys.size(); ++i)
        {
            if (keys[i] == key)
                return true;
        }

        return false;
    }

    std::string KeyValueConfig::first(const std::string& key) const
    {
        for (size_t i = 0; i < keys.size(); ++i)
        {
            if (keys[i] == key && !values[i].empty())
                return values[i][0];
        }

        return std::string();
    }

    std::vector<std::string> KeyValueConfig::all(
        const std::string& key) const
    {
        std::vector<std::string> merged;

        for (size_t i = 0; i < keys.size(); ++i)
        {
            if (keys[i] != key)
                continue;

            merged.insert(merged.end(), values[i].begin(), values[i].end());
        }

        return merged;
    }

    bool parseKeyValueConfig(
        const std::string& text,
        KeyValueConfig& configOut,
        std::string& errorOut)
    {
        configOut = KeyValueConfig();
        errorOut.clear();

        std::istringstream stream(text);
        std::string line;
        size_t lineNumber = 0;
        size_t keyCount = 0;

        while (std::getline(stream, line))
        {
            ++lineNumber;
            const std::string trimmed = trim(line);

            if (trimmed.empty())
                continue;

            if (trimmed[0] == '#')
                continue;

            const size_t equals = trimmed.find(" = ");

            if (equals == std::string::npos)
            {
                char detail[128];
                std::snprintf(
                    detail, sizeof(detail),
                    "config line %zu is not a key = value pair",
                    lineNumber);
                errorOut = detail;
                return false;
            }

            const std::string key = trim(trimmed.substr(0, equals));
            const std::string value = trim(trimmed.substr(equals + 3));

            if (key.empty())
            {
                char detail[128];
                std::snprintf(
                    detail, sizeof(detail),
                    "config line %zu has an empty key", lineNumber);
                errorOut = detail;
                return false;
            }

            configOut.keys.push_back(key);
            configOut.values.push_back(splitWhitespace(value));
            ++keyCount;
        }

        if (keyCount == 0)
        {
            errorOut = "config contains no key = value pairs";
            return false;
        }

        return true;
    }

    bool parseVersionsTsv(
        const std::string& text,
        std::vector<VersionsRow>& rowsOut,
        std::string& errorOut)
    {
        rowsOut.clear();
        errorOut.clear();

        std::istringstream stream(text);
        std::string line;
        std::vector<std::string> columns;
        bool headerSeen = false;

        while (std::getline(stream, line))
        {
            const std::string trimmed = trim(line);

            if (trimmed.empty())
                continue;

            if (trimmed.compare(0, 2, "##") == 0)
                continue;

            std::vector<std::string> fields = split(trimmed, '|');

            if (!headerSeen)
            {
                columns.clear();

                for (size_t i = 0; i < fields.size(); ++i)
                    columns.push_back(columnName(fields[i]));

                if (columns.empty() || columns[0] != "Region")
                {
                    errorOut = "versions table has no Region column";
                    return false;
                }

                headerSeen = true;
                continue;
            }

            if (fields.size() != columns.size())
            {
                errorOut =
                    "versions row has " +
                    std::to_string(fields.size()) +
                    " fields but the header has " +
                    std::to_string(columns.size());
                return false;
            }

            VersionsRow row;

            for (size_t i = 0; i < columns.size(); ++i)
            {
                const std::string& name = columns[i];
                const std::string& value = fields[i];

                if (name == "Region")
                    row.region = value;
                else if (name == "BuildConfig")
                    row.buildConfig = value;
                else if (name == "CDNConfig")
                    row.cdnConfig = value;
                else if (name == "KeyRing")
                    row.keyRing = value;
                else if (name == "BuildId")
                    row.buildId = value;
                else if (name == "VersionsName")
                    row.versionsName = value;
                else if (name == "ProductConfig")
                    row.productConfig = value;
            }

            rowsOut.push_back(row);
        }

        if (!headerSeen)
        {
            errorOut = "versions table is empty";
            return false;
        }

        if (rowsOut.empty())
        {
            errorOut = "versions table has no data rows";
            return false;
        }

        return true;
    }

    bool parseCdnsTsv(
        const std::string& text,
        std::vector<CdnsRow>& rowsOut,
        std::string& errorOut)
    {
        rowsOut.clear();
        errorOut.clear();

        std::istringstream stream(text);
        std::string line;
        std::vector<std::string> columns;
        bool headerSeen = false;

        while (std::getline(stream, line))
        {
            const std::string trimmed = trim(line);

            if (trimmed.empty())
                continue;

            if (trimmed.compare(0, 2, "##") == 0)
                continue;

            std::vector<std::string> fields = split(trimmed, '|');

            if (!headerSeen)
            {
                columns.clear();

                for (size_t i = 0; i < fields.size(); ++i)
                    columns.push_back(columnName(fields[i]));

                if (columns.empty() || columns[0] != "Name")
                {
                    errorOut = "cdns table has no Name column";
                    return false;
                }

                headerSeen = true;
                continue;
            }

            if (fields.size() != columns.size())
            {
                errorOut =
                    "cdns row has " + std::to_string(fields.size()) +
                    " fields but the header has " +
                    std::to_string(columns.size());
                return false;
            }

            CdnsRow row;

            for (size_t i = 0; i < columns.size(); ++i)
            {
                const std::string& name = columns[i];
                const std::string& value = fields[i];

                if (name == "Name")
                    row.name = value;
                else if (name == "Path")
                    row.path = value;
                else if (name == "Hosts")
                    row.hosts = splitWhitespace(value);
                else if (name == "Servers")
                    row.servers = splitWhitespace(value);
                else if (name == "ConfigPath")
                    row.configPath = value;
            }

            rowsOut.push_back(row);
        }

        if (!headerSeen)
        {
            errorOut = "cdns table is empty";
            return false;
        }

        if (rowsOut.empty())
        {
            errorOut = "cdns table has no data rows";
            return false;
        }

        return true;
    }

    bool selectVersionsRow(
        const std::vector<VersionsRow>& rows,
        const std::string& region,
        VersionsRow& rowOut)
    {
        for (size_t i = 0; i < rows.size(); ++i)
        {
            if (rows[i].region == region)
            {
                rowOut = rows[i];
                return true;
            }
        }

        return false;
    }

    bool selectCdnsRow(
        const std::vector<CdnsRow>& rows,
        const std::string& name,
        CdnsRow& rowOut)
    {
        for (size_t i = 0; i < rows.size(); ++i)
        {
            if (rows[i].name == name)
            {
                rowOut = rows[i];
                return true;
            }
        }

        if (rows.empty())
            return false;

        rowOut = rows[0];
        return true;
    }

    bool parseCdnConfigArchives(
        const KeyValueConfig& config,
        CdnConfigArchives& archivesOut,
        std::string& errorOut)
    {
        archivesOut = CdnConfigArchives();
        errorOut.clear();

        if (!config.has("archives"))
        {
            errorOut = "CDN config has no archives key";
            return false;
        }

        archivesOut.archives = config.all("archives");

        if (archivesOut.archives.empty())
        {
            errorOut = "CDN config archives list is empty";
            return false;
        }

        if (config.has("archives-index-size"))
        {
            if (!parseUnsignedList(
                    config.all("archives-index-size"),
                    archivesOut.archiveIndexSizes, errorOut))
            {
                return false;
            }

            if (archivesOut.archiveIndexSizes.size() !=
                archivesOut.archives.size())
            {
                errorOut =
                    "archives-index-size does not match the archives list";
                return false;
            }
        }

        if (config.has("patch-archives"))
        {
            archivesOut.patchArchives = config.all("patch-archives");

            if (config.has("patch-archives-index-size"))
            {
                if (!parseUnsignedList(
                        config.all("patch-archives-index-size"),
                        archivesOut.patchArchiveIndexSizes, errorOut))
                {
                    return false;
                }

                if (archivesOut.patchArchiveIndexSizes.size() !=
                    archivesOut.patchArchives.size())
                {
                    errorOut =
                        "patch-archives-index-size does not match the "
                        "patch-archives list";
                    return false;
                }
            }
        }

        archivesOut.archiveGroup = config.first("archive-group");
        archivesOut.patchArchiveGroup = config.first("patch-archive-group");
        archivesOut.fileIndex = config.first("file-index");
        archivesOut.patchFileIndex = config.first("patch-file-index");
        return true;
    }

    bool parseBuildManifests(
        const KeyValueConfig& config,
        BuildManifests& manifestsOut,
        std::string& errorOut)
    {
        manifestsOut = BuildManifests();
        errorOut.clear();

        if (!config.has("root") || !config.has("encoding"))
        {
            errorOut = "build config must carry root and encoding";
            return false;
        }

        manifestsOut.root = config.first("root");
        manifestsOut.encoding = config.first("encoding");
        manifestsOut.install = config.all("install");
        manifestsOut.download = config.all("download");
        manifestsOut.size = config.all("size");
        manifestsOut.buildName = config.first("build-name");
        manifestsOut.buildUid = config.first("build-uid");
        manifestsOut.buildProduct = config.first("build-product");

        size_t vfs = 0;

        for (size_t i = 0; i < config.keys.size(); ++i)
        {
            const std::string& key = config.keys[i];

            if (key.compare(0, 4, "vfs-") != 0)
                continue;

            if (key == "vfs-root")
                continue;

            if (key.size() > 4 && key.compare(key.size() - 5, 5, "-size") == 0)
                continue;

            ++vfs;
        }

        manifestsOut.vfsEntries = vfs;

        if (manifestsOut.root.size() != 32)
        {
            errorOut = "build config root is not a 32-character hash";
            return false;
        }

        if (manifestsOut.encoding.size() != 32)
        {
            errorOut = "build config encoding is not a 32-character hash";
            return false;
        }

        return true;
    }

    bool loadVersionsAndCdns(
        ConfigSourceKind kind,
        const std::string& location,
        int timeoutSeconds,
        std::string& versionsTextOut,
        std::string& cdnsTextOut,
        std::string& errorOut)
    {
        versionsTextOut.clear();
        cdnsTextOut.clear();
        errorOut.clear();

        if (kind == ConfigSourceKind::LocalDirectory)
        {
            std::string base = location;

            if (!base.empty() && base[base.size() - 1] != '/' &&
                base[base.size() - 1] != '\\')
            {
                base += "/";
            }

            if (!readWholeFile(base + "versions", versionsTextOut, errorOut))
                return false;

            if (!readWholeFile(base + "cdns", cdnsTextOut, errorOut))
                return false;

            return true;
        }

        if (location.empty())
        {
            errorOut = "versions URL is empty";
            return false;
        }

        HttpRequestOptions options;
        options.timeoutSeconds = timeoutSeconds;

        HttpResult versionsResult;

        if (!httpGetToString(
                location, options, versionsResult, versionsTextOut,
                4u * 1024u * 1024u, errorOut))
        {
            return false;
        }

        const size_t marker = location.rfind("versions");

        if (marker == std::string::npos ||
            marker + 8 != location.size())
        {
            errorOut =
                "versions URL does not end in \"versions\"; cannot derive "
                "the cdns URL";
            return false;
        }

        const std::string cdnsUrl =
            location.substr(0, marker) + "cdns";

        HttpResult cdnsResult;

        if (!httpGetToString(
                cdnsUrl, options, cdnsResult, cdnsTextOut,
                4u * 1024u * 1024u, errorOut))
        {
            return false;
        }

        return true;
    }
}
