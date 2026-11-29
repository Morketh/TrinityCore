#include "ngdp_parse.hpp"

#include <cstdlib>

namespace bfa_cdn_downloader
{
    namespace
    {
        std::string stripTrailing(const std::string& text)
        {
            size_t end = text.size();

            while (end > 0 &&
                (text[end - 1] == '\r' || text[end - 1] == '\n'))
                --end;

            return text.substr(0, end);
        }

        bool parseSizeList(
            const KeyValueConfig& config,
            const std::string& key,
            std::vector<uint64_t>& sizesOut)
        {
            const std::vector<std::string> raw = config.all(key);

            for (size_t i = 0; i < raw.size(); ++i)
            {
                if (raw[i].empty())
                    return false;

                char* end = nullptr;
                const unsigned long long value =
                    strtoull(raw[i].c_str(), &end, 10);

                if (end == nullptr || *end != '\0')
                    return false;

                sizesOut.push_back(static_cast<uint64_t>(value));
            }

            return true;
        }
    }

    std::vector<std::string> splitString(
        const std::string& text,
        char delimiter)
    {
        std::vector<std::string> parts;
        std::string current;

        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == delimiter)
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

    bool isLowerHex(const std::string& value, size_t length)
    {
        if (value.size() != length)
            return false;

        for (size_t i = 0; i < value.size(); ++i)
        {
            const char character = value[i];
            const bool digit = character >= '0' && character <= '9';
            const bool lowerHexLetter =
                character >= 'a' && character <= 'f';

            if (!digit && !lowerHexLetter)
                return false;
        }

        return true;
    }

    bool parseNgdpTsv(
        const std::string& content,
        std::vector<std::string>& columnNames,
        std::vector<std::vector<std::string> >& rows,
        std::string& errorOut)
    {
        columnNames.clear();
        rows.clear();

        const std::vector<std::string> lines =
            splitString(content, '\n');

        size_t lineIndex = 0;
        bool headerFound = false;

        for (size_t i = 0; i < lines.size(); ++i)
        {
            const std::string line = stripTrailing(lines[i]);

            if (line.empty())
                continue;

            if (!headerFound)
            {
                // Header cells look like "Name!STRING:0".
                const std::vector<std::string> cells =
                    splitString(line, '|');

                for (size_t c = 0; c < cells.size(); ++c)
                {
                    const std::vector<std::string> nameParts =
                        splitString(cells[c], '!');

                    if (nameParts.empty() || nameParts[0].empty())
                    {
                        errorOut = "malformed TSV header cell";
                        return false;
                    }

                    columnNames.push_back(nameParts[0]);
                }

                headerFound = true;
                lineIndex = 0;
                continue;
            }

            const std::vector<std::string> cells =
                splitString(line, '|');

            if (cells.size() != columnNames.size())
            {
                errorOut =
                    "TSV row column count mismatch at data row " +
                    std::to_string(lineIndex);
                return false;
            }

            rows.push_back(cells);
            ++lineIndex;
        }

        if (!headerFound || columnNames.empty())
        {
            errorOut = "no TSV header row found";
            return false;
        }

        if (rows.empty())
        {
            errorOut = "TSV table contains no data rows";
            return false;
        }

        return true;
    }

    bool selectTsvRow(
        const std::vector<std::string>& columnNames,
        const std::vector<std::vector<std::string> >& rows,
        const std::string& region,
        std::vector<std::string>& rowOut,
        std::string& errorOut)
    {
        if (columnNames.empty())
        {
            errorOut = "empty TSV table";
            return false;
        }

        const std::vector<std::string>* fallback = nullptr;

        for (size_t i = 0; i < rows.size(); ++i)
        {
            if (rows[i].empty())
                continue;

            if (rows[i][0] == region)
            {
                rowOut = rows[i];
                return true;
            }

            if (rows[i][0] == "xx")
                fallback = &rows[i];
        }

        if (fallback != nullptr)
        {
            rowOut = *fallback;
            return true;
        }

        errorOut = "region not present in TSV table: " + region;
        return false;
    }

    bool parseVersionsRow(
        const std::vector<std::string>& columnNames,
        const std::vector<std::string>& row,
        VersionsRow& versionsOut,
        std::string& errorOut)
    {
        versionsOut = VersionsRow();

        for (size_t i = 0; i < columnNames.size() && i < row.size();
            ++i)
        {
            const std::string& name = columnNames[i];

            if (name == "Region")
                versionsOut.region = row[i];
            else if (name == "BuildConfig")
                versionsOut.buildConfig = row[i];
            else if (name == "CDNConfig")
                versionsOut.cdnConfig = row[i];
            else if (name == "KeyRing")
                versionsOut.keyRing = row[i];
            else if (name == "BuildId")
                versionsOut.buildId = row[i];
            else if (name == "VersionsName")
                versionsOut.versionsName = row[i];
            else if (name == "ProductConfig")
                versionsOut.productConfig = row[i];
        }

        if (versionsOut.region.empty() ||
            !isLowerHex(versionsOut.buildConfig, 32) ||
            !isLowerHex(versionsOut.cdnConfig, 32))
        {
            errorOut =
                "versions row missing region or malformed "
                "BuildConfig/CDNConfig hashes";
            return false;
        }

        return true;
    }

    bool parseCdnsRow(
        const std::vector<std::string>& columnNames,
        const std::vector<std::string>& row,
        CdnsRow& cdnsOut,
        std::string& errorOut)
    {
        cdnsOut = CdnsRow();

        for (size_t i = 0; i < columnNames.size() && i < row.size();
            ++i)
        {
            const std::string& name = columnNames[i];

            if (name == "Name")
                cdnsOut.region = row[i];
            else if (name == "Path")
                cdnsOut.path = row[i];
            else if (name == "Hosts")
                cdnsOut.hosts = splitString(row[i], ' ');
            else if (name == "Servers")
                cdnsOut.servers = splitString(row[i], ' ');
            else if (name == "ConfigPath")
                cdnsOut.configPath = row[i];
        }

        if (cdnsOut.path.empty() || cdnsOut.hosts.empty())
        {
            errorOut = "cdns row missing Path or Hosts";
            return false;
        }

        // Drop empty trailing cells from double spaces.
        std::vector<std::string> cleanedHosts;

        for (size_t i = 0; i < cdnsOut.hosts.size(); ++i)
        {
            if (!cdnsOut.hosts[i].empty())
                cleanedHosts.push_back(cdnsOut.hosts[i]);
        }

        cdnsOut.hosts.swap(cleanedHosts);

        if (cdnsOut.hosts.empty())
        {
            errorOut = "cdns row has no usable hosts";
            return false;
        }

        return true;
    }

    bool parseKeyValueConfig(
        const std::string& content,
        KeyValueConfig& configOut,
        std::string& errorOut)
    {
        configOut = KeyValueConfig();

        const std::vector<std::string> lines =
            splitString(content, '\n');

        for (size_t i = 0; i < lines.size(); ++i)
        {
            const std::string line = stripTrailing(lines[i]);

            if (line.empty() || line[0] == '#')
                continue;

            const size_t equals = line.find('=');

            if (equals == std::string::npos)
            {
                errorOut = "config line without '=': " + line;
                return false;
            }

            std::string key = line.substr(0, equals);
            std::string valueText = line.substr(equals + 1);

            // Trim spaces around the key and value list.
            while (!key.empty() && key[key.size() - 1] == ' ')
                key.erase(key.size() - 1);
            while (!key.empty() && key[0] == ' ')
                key.erase(0, 1);

            size_t valueStart = 0;

            while (valueStart < valueText.size() &&
                valueText[valueStart] == ' ')
                ++valueStart;

            size_t valueEnd = valueText.size();

            while (valueEnd > valueStart &&
                valueText[valueEnd - 1] == ' ')
                --valueEnd;

            const std::string trimmedValue =
                valueText.substr(valueStart, valueEnd - valueStart);

            std::vector<std::string> values;

            if (!trimmedValue.empty())
            {
                values = splitString(trimmedValue, ' ');

                std::vector<std::string> cleaned;

                for (size_t v = 0; v < values.size(); ++v)
                {
                    if (!values[v].empty())
                        cleaned.push_back(values[v]);
                }

                values.swap(cleaned);
            }

            if (key.empty())
            {
                errorOut = "config line with empty key";
                return false;
            }

            if (configOut.has(key))
            {
                errorOut = "duplicate config key: " + key;
                return false;
            }

            configOut.keys.push_back(key);
            configOut.values.push_back(values);
        }

        if (configOut.keys.empty())
        {
            errorOut = "config file contains no keys";
            return false;
        }

        return true;
    }

    bool parseBuildConfig(
        const KeyValueConfig& config,
        BuildConfigInfo& infoOut,
        std::string& errorOut)
    {
        infoOut = BuildConfigInfo();

        infoOut.root = config.first("root");
        infoOut.rootSize = config.first("root-size");
        infoOut.encoding = config.first("encoding");
        infoOut.encodingSize = config.first("encoding-size");
        infoOut.encodingKeys = config.all("encoding");
        infoOut.encodingKeySizes.clear();

        if (!parseSizeList(
                config, "encoding-size", infoOut.encodingKeySizes))
        {
            errorOut = "malformed encoding-size list";
            return false;
        }

        infoOut.install = config.all("install");
        infoOut.installSizes = config.all("install-size");
        infoOut.download = config.all("download");
        infoOut.downloadSizes = config.all("download-size");
        infoOut.size = config.all("size");
        infoOut.sizeSizes = config.all("size-size");
        infoOut.buildName = config.first("build-name");
        infoOut.buildUid = config.first("build-uid");
        infoOut.buildProduct = config.first("build-product");

        if (!isLowerHex(infoOut.root, 32))
        {
            errorOut = "build config has no valid root hash";
            return false;
        }

        // encoding lists a ckey/espec pair in modern builds; the
        // first value is the file hash.
        if (infoOut.encoding.empty() ||
            !isLowerHex(infoOut.encoding, 32))
        {
            errorOut = "build config has no valid encoding hash";
            return false;
        }

        if (infoOut.encodingSize.empty())
        {
            errorOut = "build config has no encoding-size";
            return false;
        }

        infoOut.valid = true;
        return true;
    }

    bool parseCdnConfig(
        const KeyValueConfig& config,
        CdnConfigInfo& infoOut,
        std::string& errorOut)
    {
        infoOut = CdnConfigInfo();

        infoOut.archives = config.all("archives");
        infoOut.patchArchives = config.all("patch-archives");
        infoOut.fileIndex = config.first("file-index");
        infoOut.fileIndexSize = 0;
        infoOut.patchFileIndex = config.first("patch-file-index");
        infoOut.patchFileIndexSize = 0;

        if (!parseSizeList(
                config, "archives-index-size",
                infoOut.archiveIndexSizes))
        {
            errorOut = "malformed archives-index-size list";
            return false;
        }

        if (!parseSizeList(
                config, "patch-archives-index-size",
                infoOut.patchArchiveIndexSizes))
        {
            errorOut = "malformed patch-archives-index-size list";
            return false;
        }

        const std::vector<std::string> fileIndexSize =
            config.all("file-index-size");

        if (!fileIndexSize.empty())
        {
            char* end = nullptr;
            const unsigned long long value =
                strtoull(fileIndexSize[0].c_str(), &end, 10);

            if (end == nullptr || *end != '\0')
            {
                errorOut = "malformed file-index-size";
                return false;
            }

            infoOut.fileIndexSize = static_cast<uint64_t>(value);
        }

        const std::vector<std::string> patchFileIndexSize =
            config.all("patch-file-index-size");

        if (!patchFileIndexSize.empty())
        {
            char* end = nullptr;
            const unsigned long long value =
                strtoull(patchFileIndexSize[0].c_str(), &end, 10);

            if (end == nullptr || *end != '\0')
            {
                errorOut = "malformed patch-file-index-size";
                return false;
            }

            infoOut.patchFileIndexSize =
                static_cast<uint64_t>(value);
        }

        for (size_t i = 0; i < infoOut.archives.size(); ++i)
        {
            if (!isLowerHex(infoOut.archives[i], 32))
            {
                errorOut = "malformed archive hash in cdn config";
                return false;
            }
        }

        if (!infoOut.archives.empty() &&
            infoOut.archiveIndexSizes.size() !=
                infoOut.archives.size())
        {
            errorOut =
                "archives and archives-index-size counts differ";
            return false;
        }

        infoOut.valid = true;
        return true;
    }
}
