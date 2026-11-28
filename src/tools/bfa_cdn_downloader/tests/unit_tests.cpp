#include "../blte.hpp"
#include "../casc_index.hpp"
#include "../cdn_types.hpp"
#include "../cli.hpp"
#include "../download_session.hpp"
#include "../exe_discovery.hpp"
#include "../file_backend.hpp"
#include "../hash_utils.hpp"
#include "../http_client.hpp"
#include "../ngdp_parse.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace bfa_cdn_downloader;

namespace
{
    // ------------------------------------------------------------
    // Synthetic content builders (mirror the documented formats).
    // ------------------------------------------------------------

    void appendU32Be(std::vector<uint8_t>& data, uint32_t value)
    {
        data.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
        data.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
        data.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
        data.push_back(static_cast<uint8_t>(value & 0xFF));
    }

    void appendU32Le(std::vector<uint8_t>& data, uint32_t value)
    {
        data.push_back(static_cast<uint8_t>(value & 0xFF));
        data.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
        data.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
        data.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
    }

    std::vector<uint8_t> md5Bytes(const std::vector<uint8_t>& data)
    {
        unsigned char digest[16];
        computeMd5(data, digest);
        return std::vector<uint8_t>(digest, digest + 16);
    }

    std::vector<uint8_t> makeBlteFile(
        const std::vector<uint8_t>& payload)
    {
        // Single uncompressed 'N' frame with a valid block hash.
        std::vector<uint8_t> raw;
        raw.push_back('N');
        raw.insert(raw.end(), payload.begin(), payload.end());

        const uint32_t headerSize = 12 + 24;

        std::vector<uint8_t> file;
        file.push_back('B');
        file.push_back('L');
        file.push_back('T');
        file.push_back('E');
        appendU32Be(file, headerSize);
        file.push_back(0xF);
        file.push_back(0x00);
        file.push_back(0x00);
        file.push_back(0x01);
        appendU32Be(file, static_cast<uint32_t>(raw.size()));
        appendU32Be(file, static_cast<uint32_t>(payload.size()));

        const std::vector<uint8_t> hash = md5Bytes(raw);
        file.insert(file.end(), hash.begin(), hash.end());
        file.insert(file.end(), raw.begin(), raw.end());
        return file;
    }

    std::vector<uint8_t> makeArchiveIndex(
        const std::vector<std::vector<uint8_t> >& keys,
        const std::vector<uint64_t>& sizes,
        const std::vector<uint64_t>& offsets)
    {
        const size_t keyBytes = 16;
        const size_t sizeBytes = 4;
        const size_t offsetBytes = 4;
        const size_t entrySize = keyBytes + sizeBytes + offsetBytes;
        const size_t blockSize = 4096;
        const size_t entriesPerBlock = blockSize / entrySize;
        const size_t entryCount = keys.size();
        size_t blockCount =
            (entryCount + entriesPerBlock - 1) / entriesPerBlock;

        if (blockCount == 0)
            blockCount = 1;

        std::vector<uint8_t> data;
        std::vector<std::vector<uint8_t> > lastKeys;
        std::vector<std::vector<uint8_t> > blockHashes;

        size_t index = 0;

        for (size_t block = 0; block < blockCount; ++block)
        {
            const size_t blockStart = data.size();
            std::vector<uint8_t> lastKey(keyBytes, 0x00);

            for (size_t entry = 0;
                entry < entriesPerBlock && index < entryCount;
                ++entry)
            {
                data.insert(data.end(),
                    keys[index].begin(), keys[index].end());
                appendU32Be(data, static_cast<uint32_t>(sizes[index]));
                appendU32Be(data, static_cast<uint32_t>(offsets[index]));
                lastKey = keys[index];
                ++index;
            }

            data.resize(blockStart + blockSize, 0x00);

            std::vector<uint8_t> blockBytes(
                data.begin() +
                    static_cast<std::ptrdiff_t>(blockStart),
                data.begin() +
                    static_cast<std::ptrdiff_t>(blockStart + blockSize));

            const std::vector<uint8_t> digest = md5Bytes(blockBytes);
            blockHashes.push_back(
                std::vector<uint8_t>(digest.begin(), digest.begin() + 8));
            lastKeys.push_back(lastKey);
        }

        for (size_t block = 0; block < blockCount; ++block)
            data.insert(data.end(),
                lastKeys[block].begin(), lastKeys[block].end());

        for (size_t block = 0; block < blockCount; ++block)
            data.insert(data.end(),
                blockHashes[block].begin(), blockHashes[block].end());

        // Footer.
        std::vector<uint8_t> footer;
        const std::vector<uint8_t> tocHash =
            md5Bytes(std::vector<uint8_t>(1, 0xAB));
        footer.insert(footer.end(), tocHash.begin(), tocHash.begin() + 8);
        footer.push_back(1);   // formatRevision
        footer.push_back(0);   // flags0
        footer.push_back(0);   // flags1
        footer.push_back(static_cast<uint8_t>(blockSize >> 10));
        footer.push_back(static_cast<uint8_t>(offsetBytes));
        footer.push_back(static_cast<uint8_t>(sizeBytes));
        footer.push_back(static_cast<uint8_t>(keyBytes));
        footer.push_back(8);   // hashBytes
        appendU32Le(footer, static_cast<uint32_t>(entryCount));

        std::vector<uint8_t> footerBody(
            footer.begin() + 8, footer.end());
        footerBody.insert(footerBody.end(), 8, 0x00);

        const std::vector<uint8_t> footerDigest =
            md5Bytes(footerBody);
        footer.insert(footer.end(),
            footerDigest.begin(), footerDigest.begin() + 8);

        data.insert(data.end(), footer.begin(), footer.end());
        return data;
    }

    std::string footerMd5Hex(const std::vector<uint8_t>& index)
    {
        std::vector<uint8_t> footer(
            index.end() - 28, index.end());
        std::string hex;
        computeMd5Hex(footer, hex);
        return hex;
    }

    std::vector<uint8_t> toBytes(const std::string& text)
    {
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    void removeDirectoryIfEmpty(const std::string& path)
    {
#ifdef _WIN32
        RemoveDirectoryA(path.c_str());
#else
        rmdir(path.c_str());
#endif
    }

    // ------------------------------------------------------------
    // Test harness.
    // ------------------------------------------------------------

    size_t passedCount = 0;
    size_t failedCount = 0;

    void expect(bool condition, const char* name)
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

    // ------------------------------------------------------------
    // 1/2/3: executable CDN configuration discovery.
    // ------------------------------------------------------------

    void testDiscoveryFindsPlantedEndpoints()
    {
        std::vector<uint8_t> fakeExe(4096, 0x90);
        const std::string versions =
            "http://cdn.example.test/versions/35662";
        const std::string cdns =
            "http://cdn.example.test/cdns/35662";

        std::memcpy(fakeExe.data() + 100, versions.c_str(),
            versions.size() + 1);
        std::memcpy(fakeExe.data() + 300, cdns.c_str(),
            cdns.size() + 1);

        DiscoveredEndpoints endpoints;
        const bool ok =
            discoverCdnEndpoints(fakeExe, endpoints);

        expect(ok &&
            endpoints.found &&
            endpoints.buildId == "35662" &&
            endpoints.cdnRoot == "http://cdn.example.test" &&
            endpoints.versionsUrlFileOffset == 100 &&
            endpoints.cdnsUrlFileOffset == 300,
            "Discovery finds planted versions/cdns endpoints");
    }

    void testDiscoveryMissingEndpoints()
    {
        std::vector<uint8_t> fakeExe(2048, 0x41);
        const std::string unrelated =
            "http://example.com/index.html";
        std::memcpy(fakeExe.data() + 64, unrelated.c_str(),
            unrelated.size() + 1);

        DiscoveredEndpoints endpoints;
        const bool ok = discoverCdnEndpoints(fakeExe, endpoints);

        expect(!ok && !endpoints.found,
            "Discovery fails without endpoint pair");
    }

    void testDiscoveryMalformedInput()
    {
        std::vector<uint8_t> empty;
        DiscoveredEndpoints endpoints;

        const bool okEmpty = discoverCdnEndpoints(empty, endpoints);

        std::vector<uint8_t> truncated(8, 0x00);
        const std::string partial = "http://c";
        std::memcpy(truncated.data(), partial.c_str(), partial.size());

        DiscoveredEndpoints endpoints2;
        const bool okTruncated =
            discoverCdnEndpoints(truncated, endpoints2);

        expect(!okEmpty && !okTruncated,
            "Discovery handles empty and malformed input");
    }

    void testDiscoveryMismatchedBuildIds()
    {
        std::vector<uint8_t> fakeExe(4096, 0x00);
        const std::string versions =
            "http://cdn.example.test/versions/35662";
        const std::string cdns =
            "http://cdn.example.test/cdns/99999";

        std::memcpy(fakeExe.data() + 100, versions.c_str(),
            versions.size() + 1);
        std::memcpy(fakeExe.data() + 400, cdns.c_str(),
            cdns.size() + 1);

        DiscoveredEndpoints endpoints;
        const bool ok = discoverCdnEndpoints(fakeExe, endpoints);

        expect(!ok, "Discovery rejects mismatched build ids");
    }

    void testDiscoveryLegacyTemplateFlag()
    {
        std::vector<uint8_t> fakeExe(8192, 0x00);
        const std::string versions =
            "http://cdn.example.test/versions/1234";
        const std::string cdns =
            "http://cdn.example.test/cdns/1234";
        const std::string legacy =
            "http://${region}.depot.battle.net:1119/${hash}.${usage}";

        std::memcpy(fakeExe.data() + 100, versions.c_str(),
            versions.size() + 1);
        std::memcpy(fakeExe.data() + 300, cdns.c_str(),
            cdns.size() + 1);
        std::memcpy(fakeExe.data() + 600, legacy.c_str(),
            legacy.size() + 1);

        DiscoveredEndpoints endpoints;
        const bool ok = discoverCdnEndpoints(fakeExe, endpoints);

        expect(ok && endpoints.legacyDepotTemplateFound,
            "Discovery flags the legacy Blizzard depot template");
    }

    // ------------------------------------------------------------
    // 4: invalid or unsupported URLs.
    // ------------------------------------------------------------

    void testParseUrl()
    {
        ParsedUrl parsed;
        std::string error;

        const bool plain =
            parseUrl("http://host.test/path/file", parsed, error);
        expect(plain && !parsed.secure && parsed.port == 80 &&
            parsed.host == "host.test" &&
            parsed.path == "/path/file",
            "parseUrl handles plain http");

        const bool secure =
            parseUrl("https://host.test:8443/x", parsed, error);
        expect(secure && parsed.secure && parsed.port == 8443 &&
            parsed.path == "/x",
            "parseUrl handles https with explicit port");

        const bool ftp =
            parseUrl("ftp://host.test/x", parsed, error);
        expect(!ftp, "parseUrl rejects unsupported schemes");

        const bool noHost =
            parseUrl("http:///path", parsed, error);
        expect(!noHost, "parseUrl rejects empty host");

        const bool badPort =
            parseUrl("http://host.test:99999/x", parsed, error);
        expect(!badPort, "parseUrl rejects invalid port");

        const bool emptyPath =
            parseUrl("http://host.test", parsed, error);
        expect(emptyPath && parsed.path == "/",
            "parseUrl defaults empty path to /");
    }

    // ------------------------------------------------------------
    // 5/6/7: NGDP table and config parsing.
    // ------------------------------------------------------------

    const char* const RealVersionsTsv =
        "Region!STRING:0|BuildConfig!HEX:16|CDNConfig!HEX:16|"
        "KeyRing!HEX:16|BuildId!DEC:4|VersionsName!String:0|"
        "ProductConfig!HEX:16\r\n"
        "us|01d99c975c422649fc50589978c9f90f|"
        "245f00b65d6d6c7cc7c52bab5c9e600c||35662|8.3.7.35662|"
        "ab6d47c111249535631472f78957688e\r\n"
        "xx|01d99c975c422649fc50589978c9f90f|"
        "245f00b65d6d6c7cc7c52bab5c9e600c||35662|8.3.7.35662|"
        "ab6d47c111249535631472f78957688e\r\n";

    const char* const RealCdnsTsv =
        "Name!STRING:0|Path!STRING:0|Hosts!STRING:0|"
        "Servers!STRING:0|ConfigPath!STRING:0\r\n"
        "us|tpr/wow|51.210.255.148:83 51.210.255.146:80 |"
        "51.210.255.148:83 51.210.255.146:80 |tpr/configs/data\r\n"
        "xx|tpr/wow|51.210.255.148:83 |51.210.255.148:83 |"
        "tpr/configs/data\r\n";

    void testVersionsParsing()
    {
        std::vector<std::string> columns;
        std::vector<std::vector<std::string> > rows;
        std::string error;

        const bool parsed = parseNgdpTsv(
            RealVersionsTsv, columns, rows, error);

        if (!parsed)
        {
            expect(false, "Versions TSV parses (captured live data)");
            return;
        }

        std::vector<std::string> row;
        const bool selected =
            selectTsvRow(columns, rows, "us", row, error);

        VersionsRow versions;
        const bool rowParsed = selected &&
            parseVersionsRow(columns, row, versions, error);

        expect(rowParsed &&
            versions.region == "us" &&
            versions.buildConfig ==
                "01d99c975c422649fc50589978c9f90f" &&
            versions.cdnConfig ==
                "245f00b65d6d6c7cc7c52bab5c9e600c" &&
            versions.buildId == "35662" &&
            versions.versionsName == "8.3.7.35662" &&
            versions.productConfig ==
                "ab6d47c111249535631472f78957688e",
            "Versions row parses with live captured values");

        // Region fallback to xx.
        std::vector<std::string> fallbackRow;
        const bool fallbackSelected =
            selectTsvRow(columns, rows, "sea", fallbackRow, error);

        VersionsRow fallbackVersions;
        const bool fallbackParsed = fallbackSelected &&
            parseVersionsRow(
                columns, fallbackRow, fallbackVersions, error);

        expect(fallbackParsed && fallbackVersions.region == "xx",
            "Unknown region falls back to xx row");

        // Malformed table.
        std::vector<std::string> badColumns;
        std::vector<std::vector<std::string> > badRows;
        const bool badParsed = parseNgdpTsv(
            "no header markers here\n", badColumns, badRows, error);
        const bool shortRowParsed = parseNgdpTsv(
            "A!STRING:0|B!STRING:0\r\nonly|one|three\r\n",
            badColumns, badRows, error);

        expect(!shortRowParsed,
            "TSV row with wrong column count rejected");
        (void)badParsed;
    }

    void testCdnsParsing()
    {
        std::vector<std::string> columns;
        std::vector<std::vector<std::string> > rows;
        std::string error;

        const bool parsed =
            parseNgdpTsv(RealCdnsTsv, columns, rows, error);

        std::vector<std::string> row;
        const bool selected = parsed &&
            selectTsvRow(columns, rows, "us", row, error);

        CdnsRow cdns;
        const bool rowParsed = selected &&
            parseCdnsRow(columns, row, cdns, error);

        expect(rowParsed &&
            cdns.path == "tpr/wow" &&
            cdns.hosts.size() == 2 &&
            cdns.hosts[0] == "51.210.255.148:83" &&
            cdns.hosts[1] == "51.210.255.146:80" &&
            cdns.configPath == "tpr/configs/data",
            "CDNs row parses with live captured values "
            "(trailing spaces cleaned)");
    }

    void testKeyValueConfigParsing()
    {
        const std::string content =
            "# Build Configuration\r\n"
            "root = 562e83d1fa3d16f479feaccfa5bb71b0\r\n"
            "encoding = 485da9fb0a171844c36d9df7c8e7beb9 "
            "b2160999f673e4bd395502a1ace055e6\r\n"
            "encoding-size = 105247097 105027877\r\n"
            "build-name = WOW-35662patch8.3.7_Retail\r\n"
            "build-uid = wow\r\n"
            "\r\n";

        KeyValueConfig config;
        std::string error;
        const bool parsed =
            parseKeyValueConfig(content, config, error);

        BuildConfigInfo info;
        const bool typed = parsed &&
            parseBuildConfig(config, info, error);

        expect(typed &&
            info.root == "562e83d1fa3d16f479feaccfa5bb71b0" &&
            info.encoding == "485da9fb0a171844c36d9df7c8e7beb9" &&
            info.encodingSize == "105247097" &&
            info.buildName == "WOW-35662patch8.3.7_Retail" &&
            info.buildUid == "wow",
            "Build config parses (live captured values)");

        // Duplicate key rejection.
        KeyValueConfig duplicateConfig;
        const bool duplicateRejected = !parseKeyValueConfig(
            "a = 1\na = 2\n", duplicateConfig, error);

        // Malformed line rejection.
        KeyValueConfig badConfig;
        const bool badRejected = !parseKeyValueConfig(
            "no equals here\n", badConfig, error);

        expect(duplicateRejected && badRejected,
            "Config parser rejects duplicates and malformed lines");
    }

    void testCdnConfigRelationshipValidation()
    {
        KeyValueConfig config;
        std::string error;

        const bool parsed = parseKeyValueConfig(
            "# CDN Configuration\n"
            "archives = aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa "
            "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n"
            "archives-index-size = 100 200\n",
            config, error);

        CdnConfigInfo info;
        const bool ok = parsed &&
            parseCdnConfig(config, info, error);

        // Count mismatch must be rejected.
        KeyValueConfig mismatchConfig;
        const bool mismatchParsed = parseKeyValueConfig(
            "archives = aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa "
            "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n"
            "archives-index-size = 100\n",
            mismatchConfig, error);

        CdnConfigInfo mismatchInfo;
        const bool mismatchOk = mismatchParsed &&
            parseCdnConfig(mismatchConfig, mismatchInfo, error);

        // Non-hex archive name must be rejected.
        KeyValueConfig badNameConfig;
        parseKeyValueConfig(
            "archives = ZZZZ\narchives-index-size = 5\n",
            badNameConfig, error);

        CdnConfigInfo badNameInfo;
        const bool badNameOk =
            parseCdnConfig(badNameConfig, badNameInfo, error);

        expect(ok && info.archives.size() == 2 &&
            info.archiveIndexSizes.size() == 2 &&
            info.archiveIndexSizes[1] == 200 &&
            !mismatchOk && !badNameOk,
            "CDN config validates archive/index relationships");
    }

    // ------------------------------------------------------------
    // 8/10/11: BLTE verification and index parsing.
    // ------------------------------------------------------------

    std::string writeTempFile(
        const std::string& name,
        const std::vector<uint8_t>& content)
    {
        const std::string path =
            std::string("/tmp/bfa-cdn-unit-") + name;
        std::string error;
        writeFileWhole(path, content, error);
        return path;
    }

    void testBlteVerification()
    {
        const std::vector<uint8_t> payload =
            toBytes("blte-payload-content");
        const std::vector<uint8_t> file = makeBlteFile(payload);

        const std::string goodPath =
            writeTempFile("blte-good.bin", file);

        VerificationLevel level = VerificationLevel::None;
        std::string error;

        const bool good = verifyBlteFile(
            goodPath, static_cast<long long>(file.size()),
            level, error);

        expect(good && level == VerificationLevel::BlteFrames,
            "Valid BLTE file verifies frame checksums");

        // Corrupt one payload byte.
        std::vector<uint8_t> corrupted = file;
        corrupted[corrupted.size() - 1] ^= 0xFF;

        const std::string badPath =
            writeTempFile("blte-bad.bin", corrupted);

        VerificationLevel badLevel = VerificationLevel::None;
        const bool bad = verifyBlteFile(
            badPath, static_cast<long long>(corrupted.size()),
            badLevel, error);

        expect(!bad, "Corrupted BLTE frame rejected");

        // Wrong expected size.
        VerificationLevel sizeLevel = VerificationLevel::None;
        const bool sizeMismatch = verifyBlteFile(
            goodPath,
            static_cast<long long>(file.size()) + 1,
            sizeLevel, error);

        expect(!sizeMismatch, "BLTE size mismatch rejected");

        std::remove(goodPath.c_str());
        std::remove(badPath.c_str());
    }

    void testArchiveIndexParsing()
    {
        std::vector<std::vector<uint8_t> > keys;
        std::vector<uint64_t> sizes;
        std::vector<uint64_t> offsets;

        std::vector<uint8_t> key1(16, 0x11);
        std::vector<uint8_t> key2(16, 0x22);
        keys.push_back(key1);
        keys.push_back(key2);
        sizes.push_back(1000);
        sizes.push_back(500);
        offsets.push_back(0);
        offsets.push_back(1000);

        const std::vector<uint8_t> index =
            makeArchiveIndex(keys, sizes, offsets);
        const std::string name = footerMd5Hex(index);

        ArchiveIndexInfo info;
        std::string error;

        const bool parsed = parseAndVerifyArchiveIndex(
            index, name, info, error);

        expect(parsed &&
            info.entries.size() == 2 &&
            info.footer.numElements == 2 &&
            info.maximumFragmentEnd == 1500 &&
            info.entries[1].encodedSize == 500 &&
            info.entries[1].archiveOffset == 1000,
            "Synthetic archive index parses and verifies naming");

        // Wrong expected name.
        ArchiveIndexInfo wrongInfo;
        const bool wrongName = parseAndVerifyArchiveIndex(
            index,
            "00000000000000000000000000000000",
            wrongInfo, error);

        // Corrupted footer hash.
        std::vector<uint8_t> corrupted = index;
        corrupted[corrupted.size() - 1] ^= 0xFF;

        ArchiveIndexInfo corruptInfo;
        const bool corrupt = parseAndVerifyArchiveIndex(
            corrupted, name, corruptInfo, error);

        expect(!wrongName && !corrupt,
            "Index naming mismatch and footer corruption rejected");
    }

    void testMd5Utilities()
    {
        // RFC 1321 test vector.
        std::string digest;
        const bool ok =
            computeMd5Hex(toBytes("abc"), digest);

        expect(ok && digest ==
            "900150983cd24fb0d6963f7d28e17f72",
            "MD5 matches the RFC 1321 test vector");

        std::string sha;
        const bool shaOk =
            computeSha256Hex(toBytes("abc"), sha);

        expect(shaOk && sha ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9c"
            "b410ff61f20015ad",
            "SHA-256 matches the FIPS test vector");
    }

    // ------------------------------------------------------------
    // 9: manifest generation.
    // ------------------------------------------------------------

    void testManifestRendering()
    {
        CliOptions options;
        options.exePath = "/input/Wow.exe";
        options.outputDirectory = "/output";
        options.dryRun = true;

        SessionResult result;
        result.exeSize = 45646824;
        result.exeSha256 = "8177403a";
        result.endpoints.versionsUrl =
            "http://cdn.test/versions/35662";
        result.endpoints.versionsUrlFileOffset = 0x100;
        result.endpoints.cdnsUrl =
            "http://cdn.test/cdns/35662";
        result.endpoints.buildId = "35662";
        result.versions.region = "us";
        result.versions.versionsName = "8.3.7.35662";
        result.buildConfigHash = "bc";
        result.cdnConfigHash = "cc";

        ManifestFileEntry entry;
        entry.logicalName = "encoding";
        entry.cdnUrl = "http://cdn.test/config/ab/cd/abcdef";
        entry.relativeOutputPath = "cdn/config/ab/cd/abcdef";
        entry.expectedSize = 105;
        entry.actualSize = 105;
        entry.verification = VerificationLevel::BlteFrames;
        entry.status = FileStatus::Downloaded;
        entry.detail = "quote\" and backslash\\ test";
        result.files.push_back(entry);

        result.warnings.push_back("warning text");
        result.unresolved.push_back("unresolved text");

        const std::string json =
            renderManifestJson(options, result, "2026-01-01T00:00:00Z");

        const bool hasCore =
            json.find("\"manifest_version\": 1") != std::string::npos &&
            json.find("\"sha256\": \"8177403a\"") != std::string::npos &&
            json.find("\"timestamp_utc\": \"2026-01-01T00:00:00Z\"") !=
                std::string::npos &&
            json.find("\"logical_name\": \"encoding\"") !=
                std::string::npos &&
            json.find("\"verification\": \"blte-frames\"") !=
                std::string::npos &&
            json.find("\"status\": \"downloaded\"") !=
                std::string::npos &&
            json.find("quote\\\" and backslash\\\\ test") !=
                std::string::npos &&
            json.find("\"dry_run\": true") != std::string::npos;

        expect(hasCore,
            "Manifest renders identity, files, escaping, and flags");
    }

    // ------------------------------------------------------------
    // 17: CLI argument validation.
    // ------------------------------------------------------------

    char* argWrap(const std::string& text)
    {
        char* buffer = new char[text.size() + 1];
        std::memcpy(buffer, text.c_str(), text.size() + 1);
        return buffer;
    }

    void testCliParsing()
    {
        const char* fixed[] = {
            "bfa_cdn_downloader",
            "--exe", "/tmp/Wow.exe",
            "--output", "/tmp/out",
            "--region", "eu",
            "--timeout", "15",
            "--dry-run",
            "--verbose",
            "--with-archives=7"
        };

        char* argvStorage[14];
        char* argvFixed[14];
        size_t count = 0;

        for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); ++i)
        {
            argvStorage[count] = argWrap(fixed[i]);
            argvFixed[count] = argvStorage[count];
            ++count;
        }

        CliOptions options;
        std::string error;

        const CliParseResult ok = parseCliOptions(
            static_cast<int>(count), argvFixed, options, error);

        expect(ok == CliParseResult::Ok &&
            options.exePath == "/tmp/Wow.exe" &&
            options.outputDirectory == "/tmp/out" &&
            options.region == "eu" &&
            options.timeoutSeconds == 15 &&
            options.dryRun &&
            options.verbose &&
            options.archivePolicy == ArchivePolicy::Limited &&
            options.maxArchives == 7,
            "CLI parses the full documented option set");

        // Missing --exe value.
        char* missingExe[] = {
            argvStorage[0],
            const_cast<char*>("--exe")
        };
        CliOptions options2;
        const CliParseResult missingValue =
            parseCliOptions(2, missingExe, options2, error);

        // No --exe at all.
        char* noExe[] = { argvStorage[0] };
        CliOptions options3;
        const CliParseResult noExeResult =
            parseCliOptions(1, noExe, options3, error);

        // Unknown argument.
        char* unknown[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--bogus")
        };
        CliOptions options4;
        const CliParseResult unknownResult =
            parseCliOptions(4, unknown, options4, error);

        // Help.
        char* help[] = {
            argvStorage[0],
            const_cast<char*>("--help")
        };
        CliOptions options5;
        const CliParseResult helpResult =
            parseCliOptions(2, help, options5, error);

        // --with-archives=all
        char* allArchives[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--with-archives=all")
        };
        CliOptions options6;
        const CliParseResult allResult =
            parseCliOptions(4, allArchives, options6, error);

        // Bad --with-archives value.
        char* badArchives[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--with-archives=zero")
        };
        CliOptions options7;
        const CliParseResult badResult =
            parseCliOptions(4, badArchives, options7, error);

        expect(missingValue == CliParseResult::Error &&
            noExeResult == CliParseResult::Error &&
            unknownResult == CliParseResult::Error &&
            helpResult == CliParseResult::HelpRequested &&
            allResult == CliParseResult::Ok &&
            options6.archivePolicy == ArchivePolicy::All &&
            badResult == CliParseResult::Error,
            "CLI rejects missing/unknown/bad arguments and --help");

        // New flags: --allow-missing and --with-patch-archives.
        char* newFlags[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--allow-missing"),
            const_cast<char*>("--with-patch-archives=all"),
            const_cast<char*>("--with-archives")
        };
        CliOptions options8;
        const CliParseResult newFlagsResult =
            parseCliOptions(6, newFlags, options8, error);

        char* limitedPatch[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--with-patch-archives=3")
        };
        CliOptions options9;
        const CliParseResult limitedPatchResult =
            parseCliOptions(4, limitedPatch, options9, error);

        char* badPatch[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--with-patch-archives=zero")
        };
        CliOptions options10;
        const CliParseResult badPatchResult =
            parseCliOptions(4, badPatch, options10, error);

        expect(newFlagsResult == CliParseResult::Ok &&
            options8.allowMissing &&
            options8.patchArchivePolicy == ArchivePolicy::All &&
            options8.archivePolicy == ArchivePolicy::All &&
            limitedPatchResult == CliParseResult::Ok &&
            options9.patchArchivePolicy == ArchivePolicy::Limited &&
            options9.maxPatchArchives == 3 &&
            !options9.allowMissing &&
            badPatchResult == CliParseResult::Error,
            "CLI parses --allow-missing and --with-patch-archives");

        for (size_t i = 0; i < count; ++i)
            delete[] argvStorage[i];
    }

    // ------------------------------------------------------------
    // File backend primitives.
    // ------------------------------------------------------------

    void testFileBackend()
    {
        std::string error;
        const std::string base =
            "/tmp/bfa-cdn-unit-backend/dir1/dir2";

        expect(makeDirectoriesRecursive(base, error),
            "makeDirectoriesRecursive creates nested directories");

        const std::string filePath = base + "/file.bin";
        const std::vector<uint8_t> content =
            toBytes("backend roundtrip");

        const bool written =
            writeFileWhole(filePath, content, error);

        std::vector<uint8_t> readBack;
        const bool read =
            readFileWhole(filePath, readBack, error);

        expect(written && read && readBack == content &&
            fileSize(filePath) ==
                static_cast<long long>(content.size()),
            "File write/read roundtrip and size");

        const std::string renamed = base + "/renamed.bin";
        const bool renamedOk =
            renameReplace(filePath, renamed, error);

        expect(renamedOk && !pathExists(filePath) &&
            pathExists(renamed),
            "renameReplace moves content into place");

        const std::string tempName =
            temporaryPathFor(renamed);
        expect(tempName != renamed &&
            tempName.find(".part-") != std::string::npos,
            "temporaryPathFor derives a distinct temp name");

        removeFileIfExists(renamed, error);
        expect(!pathExists(renamed),
            "removeFileIfExists removes the file");

        std::string missingContent;
        std::vector<uint8_t> missingData;
        const bool missingRead =
            readFileWhole(base + "/nope.bin", missingData, error);
        (void)missingContent;

        expect(!missingRead && fileSize(base + "/nope.bin") == -1,
            "Missing files report errors cleanly");

        removeDirectoryIfEmpty(base);
        removeDirectoryIfEmpty(
            base.substr(0, base.size() - 6));
    }
}

int main()
{
    std::cout << "========== BFA CDN DOWNLOADER UNIT TESTS ==========\n";

    testDiscoveryFindsPlantedEndpoints();
    testDiscoveryMissingEndpoints();
    testDiscoveryMalformedInput();
    testDiscoveryMismatchedBuildIds();
    testDiscoveryLegacyTemplateFlag();
    testParseUrl();
    testVersionsParsing();
    testCdnsParsing();
    testKeyValueConfigParsing();
    testCdnConfigRelationshipValidation();
    testBlteVerification();
    testArchiveIndexParsing();
    testMd5Utilities();
    testManifestRendering();
    testCliParsing();
    testFileBackend();

    std::cout << "\nPassed: " << passedCount
              << "\nFailed: " << failedCount << '\n';

    if (failedCount != 0)
        return 1;

    std::cout << "ALL CDN DOWNLOADER UNIT TESTS PASSED\n";
    return 0;
}
