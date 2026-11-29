#include "../archive_acquisition.hpp"
#include "../blte.hpp"
#include "../casc_index.hpp"
#include "../casc_storage.hpp"
#include "../cdn_types.hpp"
#include "../cli.hpp"
#include "../download_session.hpp"
#include "../encoding_table.hpp"
#include "../exe_discovery.hpp"
#include "../file_backend.hpp"
#include "../hash_utils.hpp"
#include "../jenkins_hash.hpp"
#include "../http_client.hpp"
#include "../ngdp_parse.hpp"
#include "../ngdp_routes.hpp"
#include "../progress.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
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

    void testArchivePlanningAndRoutes()
    {
        ArchiveIndexInfo index;
        index.footer.offsetBytes = 4;

        ArchiveIndexEntry first;
        first.key.assign(16, 0x11);
        first.encodedSize = 50;
        first.archiveOffset = 0;
        index.entries.push_back(first);

        ArchiveIndexEntry second;
        second.key.assign(16, 0x22);
        second.encodedSize = 100;
        second.archiveOffset = 200;
        index.entries.push_back(second);

        ArchiveIndexEntry duplicate = first;
        index.entries.push_back(duplicate);

        std::vector<ArchiveFragmentPlan> plan;
        std::string error;
        const bool planned = buildArchiveFragmentPlan(
            index, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "data",
            "cdn/data/aa/aa/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            plan, error);

        expect(planned && plan.size() == 2 &&
            plan[0].offset == 0 && plan[0].size == 50 &&
            plan[1].offset == 200 && plan[1].size == 100 &&
            plan[0].requiredRange == "bytes 0-49",
            "Archive fragment plan is deterministic and deduplicated");

        uint64_t start = 0;
        uint64_t end = 0;
        uint64_t total = 0;
        expect(parseContentRange("bytes 10-19/100", start, end, total) &&
            start == 10 && end == 19 && total == 100,
            "Content-Range parser accepts an exact range");
        expect(!parseContentRange("bytes 20-19/100", start, end, total),
            "Content-Range parser rejects an inverted range");
        expect(!parseContentRange("items 1-2/3", start, end, total),
            "Content-Range parser rejects a bad unit");

        const std::string archive =
            "0123456789abcdef0123456789abcdef";
        expect(dataArchivePayloadUrl("http://host", archive) ==
                "http://host/data/01/23/" + archive &&
            patchArchivePayloadUrl("http://host", archive) ==
                "http://host/patch/01/23/" + archive &&
            dataArchiveIndexUrl("http://host", archive) ==
                "http://host/data/01/23/" + archive + ".index" &&
            patchArchiveIndexUrl("http://host", archive) ==
                "http://host/patch/01/23/" + archive + ".index",
            "Data and patch archive routes are constructed distinctly");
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
                ManifestAttempt attempt;
        attempt.url = "http://cdn.test/config/ab/cd/abcdef";
        attempt.status = 206;
        attempt.contentRange = "bytes 0-104/105";
        attempt.bytesReceived = 105;
        attempt.verification = "blte-frames";
        entry.attempts.push_back(attempt);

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

        const bool hasAttempt =
            json.find("\"attempts\": [") != std::string::npos &&
            json.find("\"http_status\": 206") != std::string::npos &&
            json.find("\"content_range\": \"bytes 0-104/105\"") !=
                std::string::npos &&
            json.find("\"bytes_received\": 105") != std::string::npos &&
            json.find("\"verification_result\": \"blte-frames\"") !=
                std::string::npos;

        expect(hasCore,
            "Manifest renders identity, files, escaping, and flags");

        expect(hasAttempt,
            "Manifest preserves per-attempt URL, status, range, "
            "bytes, and verification result");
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

        char* patchIndexes[] = {
            const_cast<char*>("bfa_cdn_downloader"),
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--with-patch-indexes")
        };
        CliOptions options11;
        const CliParseResult patchIndexesResult =
            parseCliOptions(4, patchIndexes, options11, error);

        char* maxFragments[] = {
            const_cast<char*>("bfa_cdn_downloader"),
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--max-archive-fragments=3")
        };
        CliOptions options12;
        const CliParseResult maxFragmentsResult =
            parseCliOptions(4, maxFragments, options12, error);

        expect(newFlagsResult == CliParseResult::Ok &&
            options8.allowMissing &&
            options8.patchArchivePolicy == ArchivePolicy::All &&
            options8.archivePolicy == ArchivePolicy::All &&
            limitedPatchResult == CliParseResult::Ok &&
            options9.patchArchivePolicy == ArchivePolicy::Limited &&
            options9.maxPatchArchives == 3 &&
            !options9.allowMissing &&
            badPatchResult == CliParseResult::Error &&
            patchIndexesResult == CliParseResult::Ok &&
            options11.withPatchIndexes &&
            maxFragmentsResult == CliParseResult::Ok &&
            options12.maxArchiveFragments == 3,
            "CLI parses --allow-missing, --with-patch-archives, "
            "--with-patch-indexes");

        char* installArgs[] = {
            const_cast<char*>("bfa_cdn_downloader"),
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--install-dir"),
            const_cast<char*>("/tmp/client-data"),
            const_cast<char*>("--casc-seed-data"),
            const_cast<char*>("/tmp/seed")
        };
        CliOptions options13;
        const CliParseResult installResult =
            parseCliOptions(7, installArgs, options13, error);

        expect(installResult == CliParseResult::Ok &&
            options13.installDirectory == "/tmp/client-data" &&
            options13.cascSeedDirectory == "/tmp/seed",
            "CLI parses --install-dir and --casc-seed-data");

        // --jobs / --jobs= / --tui / --headless.
        char* jobsArgs[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--jobs"), const_cast<char*>("6"),
            const_cast<char*>("--tui")
        };
        CliOptions optionsJobs;
        const CliParseResult jobsResult =
            parseCliOptions(6, jobsArgs, optionsJobs, error);

        char* jobsEqualsArgs[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--jobs=8"),
            const_cast<char*>("--headless")
        };
        CliOptions optionsJobsEquals;
        const CliParseResult jobsEqualsResult =
            parseCliOptions(5, jobsEqualsArgs, optionsJobsEquals, error);

        char* badJobsArgs[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--jobs=0")
        };
        CliOptions optionsBadJobs;
        const CliParseResult badJobsResult =
            parseCliOptions(4, badJobsArgs, optionsBadJobs, error);

        char* bothModesArgs[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--tui"),
            const_cast<char*>("--headless")
        };
        CliOptions optionsBothModes;
        const CliParseResult bothModesResult =
            parseCliOptions(5, bothModesArgs, optionsBothModes, error);

        char* syntheticOnly[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--casc-synthetic-metadata")
        };
        CliOptions optionsSyntheticOnly;
        const CliParseResult syntheticOnlyResult =
            parseCliOptions(4, syntheticOnly, optionsSyntheticOnly, error);

        char* syntheticOk[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--casc-storage"),
            const_cast<char*>("/tmp/storage"),
            const_cast<char*>("--casc-synthetic-metadata")
        };
        CliOptions optionsSyntheticOk;
        const CliParseResult syntheticOkResult =
            parseCliOptions(6, syntheticOk, optionsSyntheticOk, error);

        expect(syntheticOnlyResult == CliParseResult::Ok &&
                syntheticOkResult == CliParseResult::Ok &&
                optionsSyntheticOnly.cascStorageDirectory == "bfa_cdn_output" &&
                optionsSyntheticOk.cascSyntheticMetadata,
            "CLI defaults local CASC storage to the game root");

        char* reconstructOnly[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--casc-reconstruct-archive-headers")
        };
        CliOptions optionsReconstructOnly;
        const CliParseResult reconstructOnlyResult = parseCliOptions(
            4, reconstructOnly, optionsReconstructOnly, error);

        char* reconstructOk[] = {
            argvStorage[0],
            const_cast<char*>("--exe"),
            const_cast<char*>("/tmp/x"),
            const_cast<char*>("--casc-storage"),
            const_cast<char*>("/tmp/storage"),
            const_cast<char*>("--casc-reconstruct-archive-headers")
        };
        CliOptions optionsReconstructOk;
        const CliParseResult reconstructOkResult = parseCliOptions(
            6, reconstructOk, optionsReconstructOk, error);

        expect(reconstructOnlyResult == CliParseResult::Ok &&
                reconstructOkResult == CliParseResult::Ok &&
                optionsReconstructOk.cascReconstructArchiveHeaders &&
                !optionsReconstructOk.cascSyntheticMetadata,
            "CLI keeps reconstruction independent and defaults its "
            "storage to the game root");

        expect(jobsResult == CliParseResult::Ok &&
                optionsJobs.jobs == 6 && optionsJobs.tui &&
                !optionsJobs.headless &&
                jobsEqualsResult == CliParseResult::Ok &&
                optionsJobsEquals.jobs == 8 &&
                optionsJobsEquals.headless &&
                badJobsResult == CliParseResult::Error &&
                bothModesResult == CliParseResult::Error,
            "CLI parses --jobs/--tui/--headless and rejects bad values");

        for (size_t i = 0; i < count; ++i)
            delete[] argvStorage[i];
    }

    std::vector<uint8_t> decodeHexBytes(const std::string& text)
    {
        std::vector<uint8_t> out;

        for (size_t i = 0; i + 1 < text.size(); i += 2)
        {
            int value = 0;

            for (size_t half = 0; half < 2; ++half)
            {
                const char digit = text[i + half];
                int nibble = digit - '0';

                if (digit >= 'a' && digit <= 'f')
                    nibble = digit - 'a' + 10;
                else if (digit >= 'A' && digit <= 'F')
                    nibble = digit - 'A' + 10;

                value = (value << 4) | nibble;
            }

            out.push_back(static_cast<uint8_t>(value));
        }

        return out;
    }

    void testRateEstimator()
    {
        using bfa_cdn_downloader::RateEstimator;

        {
            RateEstimator estimator;
            uint64_t bytes = 0;

            for (int second = 0; second <= 40; ++second)
            {
                estimator.update(static_cast<double>(second), bytes);
                bytes += 1000;
            }

            expect(estimator.rate() > 900.0 && estimator.rate() < 1100.0,
                "ETA: stable throughput converges to the true rate");
            expect(estimator.state(40.0) == RateEstimator::State::Stable,
                "ETA: state is stable after the history threshold");

            const double eta = estimator.etaSeconds(10000, 40.0);
            expect(eta > 9.0 && eta < 11.0,
                "ETA: ten seconds of work at 1 KB/s reports ten seconds");
        }

        {
            RateEstimator estimator;
            uint64_t bytes = 0;

            for (int second = 0; second <= 20; ++second)
            {
                estimator.update(static_cast<double>(second), bytes);
                bytes += 1000;
            }

            const double before = estimator.etaSeconds(100000, 20.0);
            estimator.update(25.0, bytes + 100000);
            const double after = estimator.etaSeconds(100000 - 100000, 25.0);

            expect(before > 50.0 && before < 150.0,
                "ETA: baseline estimate is sane before the burst");
            expect(after == 0.0,
                "ETA: a completed workload reports completion, not a "
                "division");
            expect(estimator.rate() < 20000.0,
                "ETA: a single burst does not multiply the smoothed rate");
        }

        {
            RateEstimator estimator;
            uint64_t bytes = 0;

            for (int second = 0; second <= 20; ++second)
            {
                estimator.update(static_cast<double>(second), bytes);
                bytes += 1000;
            }

            for (int second = 21; second <= 90; ++second)
            {
                estimator.update(static_cast<double>(second), bytes);
                bytes += 200;
            }

            expect(estimator.rate() < 400.0,
                "ETA: sustained slowdown moves the smoothed rate");
            expect(estimator.etaSeconds(100000, 90.0) > 200.0,
                "ETA: the estimate reflects the new sustained rate");
        }

        {
            RateEstimator estimator;
            estimator.update(0.0, 0);
            estimator.update(5.0, 5000);

            expect(estimator.state(5.0) ==
                    RateEstimator::State::Estimating,
                "ETA: no confident estimate before the history threshold");
            expect(estimator.etaSeconds(5000, 5.0) < 0.0,
                "ETA: startup returns unknown instead of a number");
            expect(estimator.state(12.0) ==
                    RateEstimator::State::Provisional,
                "ETA: a provisional estimate follows the threshold");
        }

        {
            RateEstimator estimator;
            uint64_t bytes = 0;

            for (int second = 0; second <= 30; ++second)
            {
                estimator.update(static_cast<double>(second), bytes);
                bytes += 500;
            }

            const double one = estimator.etaSeconds(5000, 30.0);
            const double two = estimator.etaSeconds(10000, 30.0);

            expect(two > one * 1.9 && two < one * 2.1,
                "ETA: discovered workload scales the estimate");
        }

        {
            RateEstimator estimator;
            estimator.update(0.0, 1000);
            estimator.update(20.0, 1000);
            estimator.update(40.0, 1000);

            const double eta = estimator.etaSeconds(5000, 40.0);

            expect(eta < 0.0, "ETA: no progress means no estimate");
            expect(estimator.rate() == 0.0,
                "ETA: a stalled transfer has a zero rate, not NaN");
        }

        {
            RateEstimator estimator;
            estimator.update(0.0, 0);

            const double eta = estimator.etaSeconds(0, 0.0);

            expect(eta == 0.0,
                "ETA: zero remaining work is completion before any sample");
        }
    }

    void testOutputContract()
    {
        auto parse = [](std::vector<std::string>& args,
                        bfa_cdn_downloader::CliOptions& options,
                        std::string& error) {
            std::vector<char*> argv;

            for (size_t i = 0; i < args.size(); ++i)
                argv.push_back(&args[i][0]);

            return bfa_cdn_downloader::parseCliOptions(
                static_cast<int>(argv.size()), argv.data(), options,
                error);
        };

        std::string error;

        {
            std::vector<std::string> args = {
                "prog", "--exe", "/tmp/x", "--output", "/tmp/game" };
            bfa_cdn_downloader::CliOptions options;

            expect(parse(args, options, error) ==
                       bfa_cdn_downloader::CliParseResult::Ok &&
                   options.installDirectory == "/tmp/game" &&
                   bfa_cdn_downloader::workspaceRoot(options) ==
                       "/tmp/game/.acquisition",
                "Layout: --output defaults the game root and the workspace");
        }

        {
            std::vector<std::string> args = {
                "prog", "--exe", "/tmp/x", "--output", "/tmp/game",
                "--casc-synthetic-metadata" };
            bfa_cdn_downloader::CliOptions options;

            expect(parse(args, options, error) ==
                       bfa_cdn_downloader::CliParseResult::Ok &&
                   options.cascStorageDirectory == "/tmp/game",
                "Layout: storage defaults to the game root");
        }

        {
            std::vector<std::string> args = {
                "prog", "--exe", "/tmp/x", "--output", "/tmp/game",
                "--work-dir", "/tmp/work" };
            bfa_cdn_downloader::CliOptions options;

            expect(parse(args, options, error) ==
                       bfa_cdn_downloader::CliParseResult::Ok &&
                   bfa_cdn_downloader::workspaceRoot(options) == "/tmp/work",
                "Layout: --work-dir overrides the workspace");
        }

        {
            std::vector<std::string> args = {
                "prog", "--exe", "/tmp/x", "--output", "/tmp/game",
                "--work-dir", "/tmp/work", "--install-dir",
                "/tmp/work/root" };
            bfa_cdn_downloader::CliOptions options;

            expect(parse(args, options, error) ==
                       bfa_cdn_downloader::CliParseResult::Error,
                "Layout: an install root inside the workspace is rejected");
        }

        {
            std::vector<std::string> args = {
                "prog", "--exe", "/tmp/x", "--output", "/tmp/game",
                "--install-dir", "/tmp/other",
                "--casc-storage", "/tmp/other" };
            bfa_cdn_downloader::CliOptions options;

            expect(parse(args, options, error) ==
                       bfa_cdn_downloader::CliParseResult::Ok &&
                   options.installDirectory == "/tmp/other" &&
                   options.cascStorageDirectory == "/tmp/other" &&
                   bfa_cdn_downloader::workspaceRoot(options) ==
                       "/tmp/game/.acquisition",
                "Layout: an explicit install root keeps the workspace in "
                "--output");
        }
    }

    void testSyntheticRecordHeader()
    {
        const std::string ekey = "53d56e3aa27aeace3a67f7aa68955326";
        const uint32_t encodedSize = 28341851;
        const std::vector<uint8_t> header =
            buildSyntheticRecordHeader(ekey, encodedSize);
        const std::vector<uint8_t> ekeyBytes = decodeHexBytes(ekey);

        expect(header.size() == 30, "Synthetic header is 30 bytes");

        bool reversed = header.size() == 30;

        for (size_t i = 0; i < 16 && reversed; ++i)
        {
            if (header[i] != ekeyBytes[15 - i])
                reversed = false;
        }

        expect(reversed,
            "Synthetic header stores the EKey byte-reversed");

        const uint32_t storedSize =
            static_cast<uint32_t>(header[16]) |
            (static_cast<uint32_t>(header[17]) << 8) |
            (static_cast<uint32_t>(header[18]) << 16) |
            (static_cast<uint32_t>(header[19]) << 24);

        expect(storedSize == encodedSize,
            "Synthetic header encodes the local record size");

        expect(header[20] == 0 && header[21] == 0,
            "Synthetic header field_14 and field_15 are zero");

        const uint32_t storedJenkins =
            static_cast<uint32_t>(header[22]) |
            (static_cast<uint32_t>(header[23]) << 8) |
            (static_cast<uint32_t>(header[24]) << 16) |
            (static_cast<uint32_t>(header[25]) << 24);

        expect(storedJenkins == jenkins::hashlittle(
                   header.data(), 22, kCascJenkinsInitval),
            "Synthetic header Jenkins hash uses initval 0x3D6BE971");

        expect(header[26] == 0 && header[27] == 0 &&
                header[28] == 0 && header[29] == 0,
            "Synthetic header checksum is zero");

        expect(buildSyntheticRecordHeader("not-hex", 10).empty(),
            "Synthetic header rejects an invalid EKey");
    }

    void testSyntheticManifest()
    {
        CliOptions options;
        options.outputDirectory = "/stage";
        options.cascStorageDirectory = "/storage";

        SessionResult result;
        result.versions.versionsName = "test";
        result.buildConfigHash = std::string(32, 'a');
        result.cdnConfigHash = std::string(32, 'b');

        CascStorageResult storage;
        storage.enabled = true;
        storage.state = "complete";
        storage.storageKind =
            "CascLib-compatible synthetic-header storage";
        storage.syntheticWritten = 1;

        CascSyntheticRecordInfo record;
        record.role = "root";
        record.ckey = std::string(32, 'c');
        record.ekey = std::string(32, 'd');
        record.decodedSize = 10;
        record.cdnEncodedSize = 8;
        record.localRecordSize = 38;
        record.jenkinsOk = true;
        record.checksumHex = "00000000";
        record.checksumStatus =
            "unavailable: original CDN archive offset is unknown; "
            "checksum zeroed";
        record.verification = "decoded MD5 equals CKey";
        record.reason = "loose CDN object";
        storage.syntheticRecords.push_back(record);

        const std::string json = renderCascStorageManifest(
            options, result, storage, "2026-11-28T00:00:00Z");

        expect(json.find("\"storage_kind\": "
                   "\"CascLib-compatible synthetic-header storage\"") !=
                std::string::npos,
            "Manifest labels synthetic-header storage");

        expect(json.find("\"native_compatibility\": \"not claimed") !=
                std::string::npos,
            "Manifest makes no native-compatibility claim");

        expect(json.find("\"role\": \"root\"") != std::string::npos &&
                json.find("\"checksum\": \"00000000\"") !=
                    std::string::npos &&
                json.find("\"checksum_status\": \"unavailable") !=
                    std::string::npos &&
                json.find("\"jenkins\": \"verified\"") !=
                    std::string::npos,
            "Manifest records every synthetic record field");
    }

    void testProgressReporter()
    {
        expect(formatBytes(0) == "0 B" &&
                formatBytes(999) == "999 B" &&
                formatBytes(1000) == "1.0 KB" &&
                formatBytes(1500000) == "1.5 MB",
            "Progress formats byte counts");

        expect(formatDuration(0.0) == "00:00" &&
                formatDuration(75.0) == "01:15" &&
                formatDuration(3675.0) == "01:01:15" &&
                formatDuration(-1.0) == "--:--",
            "Progress formats durations and ETA");

        std::ostringstream summaryStream;
        ProgressReporter reporter(OutputMode::Plain, summaryStream);
        reporter.addExpected(1000, 2);
        reporter.addBytes(400);
        reporter.addUnit();
        reporter.addFailure();

        const std::string summary = reporter.summaryLine(10.0);
        expect(summary.find("400 B") != std::string::npos &&
                summary.find("1 / 2") != std::string::npos &&
                summary.find("1 failures") != std::string::npos,
            "Progress summary reports bytes, units and failures");

        reporter.addError(
            ProgressReporter::ErrorClass::NotFound,
            "encoding is not on this CDN (HTTP 404)");
        reporter.addError(
            ProgressReporter::ErrorClass::Retried,
            "fragment 0001 recovered after 2 attempts");

        const std::string classified = reporter.summaryLine(10.0);
        expect(reporter.notFoundCount() == 1 &&
                reporter.retriedCount() == 1,
            "Progress counts 404 and retried errors separately");
        expect(classified.find("1 purged (404)") != std::string::npos &&
                classified.find("1 retried") != std::string::npos,
            "Progress summary reports the error classes");
        expect(reporter.lastErrorText().find("recovered after 2") !=
                std::string::npos,
            "Progress keeps the last error diagnostic");

        std::ostringstream quiet;
        ProgressReporter headless(OutputMode::Headless, quiet);
        headless.logLine("should not appear");
        headless.addBytes(10);
        headless.stop();
        expect(quiet.str().empty(),
            "Headless progress never writes output");

        std::ostringstream plain;
        ProgressReporter plainReporter(OutputMode::Plain, plain);
        plainReporter.logLine("visible");
        expect(plain.str() == "visible\n",
            "Plain progress forwards diagnostic lines");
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

    std::vector<uint8_t> makeEncodingFile(
        bool conflicting,
        bool corruptPageHash,
        bool alternateSameSize = false)
    {
        std::vector<uint8_t> file;
        file.push_back('E');
        file.push_back('N');
        file.push_back(1);
        file.push_back(16);
        file.push_back(16);

        const uint16_t pageKb = 1;
        file.push_back(static_cast<uint8_t>((pageKb >> 8) & 0xFF));
        file.push_back(static_cast<uint8_t>(pageKb & 0xFF));
        file.push_back(static_cast<uint8_t>((pageKb >> 8) & 0xFF));
        file.push_back(static_cast<uint8_t>(pageKb & 0xFF));
        appendU32Be(file, 1);
        appendU32Be(file, 1);
        file.push_back(0);
        appendU32Be(file, 1);
        file.push_back('S');

        std::vector<uint8_t> ckeyPage(1024, 0);
        size_t offset = 0;
        size_t entryLimit = 1;

        if (conflicting)
            entryLimit = 2;

        if (alternateSameSize)
            entryLimit = 2;

        for (size_t entry = 0; entry < entryLimit; ++entry)
        {
            ckeyPage[offset++] = 1;

            uint64_t decodedSize = 4096;

            if (entry != 0 && conflicting)
                decodedSize = 8192;

            for (int shift = 32; shift >= 0; shift -= 8)
                ckeyPage[offset++] = static_cast<uint8_t>(
                    (decodedSize >> shift) & 0xFF);

            for (size_t i = 0; i < 16; ++i)
                ckeyPage[offset++] = 0x11;

            uint8_t ekeyByte = 0x22;

            if (entry != 0)
                ekeyByte = 0x33;

            for (size_t i = 0; i < 16; ++i)
                ckeyPage[offset++] = ekeyByte;
        }

        const std::vector<uint8_t> ckeyPageHash = md5Bytes(ckeyPage);

        for (size_t i = 0; i < 16; ++i)
            file.push_back(0x11);

        for (size_t i = 0; i < 16; ++i)
        {
            uint8_t hashByte = ckeyPageHash[i];

            if (corruptPageHash && i == 0)
                hashByte = static_cast<uint8_t>(ckeyPageHash[i] ^ 0xFF);

            file.push_back(hashByte);
        }

        file.insert(file.end(), ckeyPage.begin(), ckeyPage.end());

        std::vector<uint8_t> ekeyPage(1024, 0);
        const std::vector<uint8_t> ekeyPageHash = md5Bytes(ekeyPage);

        for (size_t i = 0; i < 16; ++i)
            file.push_back(0x22);

        file.insert(file.end(), ekeyPageHash.begin(), ekeyPageHash.end());
        file.insert(file.end(), ekeyPage.begin(), ekeyPage.end());
        file.push_back('T');

        return file;
    }

    void testEncodingTableParsing()
    {
        const std::string ckey(32, '1');
        const std::string ekey(32, '2');

        EncodingTable table;
        std::string error;
        const bool parsed = table.parse(makeEncodingFile(false, false), error);

        expect(parsed && table.valid() && table.entryCount() == 1,
            "Encoding table parses a valid synthetic fixture");

        EncodingEntry resolved;

        expect(table.lookup(ckey, resolved) &&
            resolved.ekey == ekey &&
            resolved.decodedSize == 4096,
            "Encoding table resolves CKey to EKey and decoded size");

        expect(!table.lookup(std::string(32, 'f'), resolved),
            "Encoding table reports a missing CKey");

        EncodingTable corrupt;
        expect(!corrupt.parse(makeEncodingFile(false, true), error),
            "Encoding table rejects a corrupt CKey page hash");

        EncodingTable conflicting;
        expect(!conflicting.parse(makeEncodingFile(true, false), error),
            "Encoding table rejects conflicting decoded sizes");

        EncodingTable alternate;
        const bool alternateParsed =
            alternate.parse(makeEncodingFile(false, false, true), error);
        EncodingEntry alternateEntry;

        expect(alternateParsed &&
            alternate.lookup(ckey, alternateEntry) &&
            alternateEntry.ekeys.size() == 2,
            "Encoding table retains alternate EKeys for one CKey");

        std::vector<uint8_t> truncated = makeEncodingFile(false, false);
        truncated.resize(truncated.size() - 1);

        EncodingTable shortTable;
        expect(!shortTable.parse(truncated, error),
            "Encoding table rejects truncated payload");
    }

    // ------------------------------------------------------------
    // 18: local CASC storage writer.
    // ------------------------------------------------------------

    uint32_t readU32Le(const std::vector<uint8_t>& data, size_t offset)
    {
        return static_cast<uint32_t>(data[offset]) |
            (static_cast<uint32_t>(data[offset + 1]) << 8) |
            (static_cast<uint32_t>(data[offset + 2]) << 16) |
            (static_cast<uint32_t>(data[offset + 3]) << 24);
    }

    CascIndexEntry makeIndexEntry(
        uint8_t first,
        uint32_t archiveIndex,
        uint32_t archiveOffset,
        uint32_t encodedSize)
    {
        CascIndexEntry entry;

        for (size_t i = 0; i < kCascIndexKeyLength; ++i)
        {
            entry.key[i] = static_cast<uint8_t>(
                (first + i * 7) & 0xFF);
        }

        entry.archiveIndex = archiveIndex;
        entry.archiveOffset = archiveOffset;
        entry.encodedSize = encodedSize;
        return entry;
    }

    void testCascStorageWriter()
    {
        std::string error;
        std::vector<CascIndexEntry> entriesOut;

        const std::vector<uint8_t> emptyBucket = buildCascIndexFile(
            0x03, std::vector<CascIndexEntry>());

        expect(emptyBucket.size() == kCascEmptyBucketSize,
            "Empty bucket uses the 0x7820 paged-zero form");

        bool zeroBody = true;

        for (size_t i = kCascHeaderAreaLength;
             i < emptyBucket.size(); ++i)
        {
            if (emptyBucket[i] != 0)
                zeroBody = false;
        }

        expect(zeroBody,
            "Empty bucket body is zero-filled after the header area");

        expect(
            parseCascIndexFile(emptyBucket, 0x03, entriesOut, error) &&
                entriesOut.empty(),
            "Empty bucket parses back with no entries");

        expect(!parseCascIndexFile(emptyBucket, 0x04, entriesOut, error),
            "Empty bucket rejects a mismatched bucket name");

        std::vector<CascIndexEntry> single;
        single.push_back(makeIndexEntry(0x5a, 3, 0x1234, 0x200));

        const std::vector<uint8_t> singleFile =
            buildCascIndexFile(0x05, single);

        expect(singleFile.size() == 58,
            "Single-entry bucket is 32 header bytes + 8 guard + 18 entry");

        expect(readU32Le(singleFile, 0) == 16,
            "Header guard declares a 16-byte header block");

        expect(singleFile[40 + 9] == 0x00 && singleFile[40 + 10] == 0xC0 &&
                singleFile[40 + 11] == 0x00 && singleFile[40 + 12] == 0x12 &&
                singleFile[40 + 13] == 0x34,
            "Storage offset is 5-byte big-endian ((archive << 30) | offset)");

        expect(singleFile[40 + 14] == 0x00 && singleFile[40 + 15] == 0x02 &&
                singleFile[40 + 16] == 0x00 && singleFile[40 + 17] == 0x00,
            "Encoded size is 4-byte little-endian");

        const bool singleParsed = parseCascIndexFile(
            singleFile, 0x05, entriesOut, error);

        expect(singleParsed && entriesOut.size() == 1 &&
                std::memcmp(entriesOut[0].key, single[0].key,
                    kCascIndexKeyLength) == 0 &&
                entriesOut[0].archiveIndex == 3 &&
                entriesOut[0].archiveOffset == 0x1234 &&
                entriesOut[0].encodedSize == 0x200,
            "Single-entry bucket parses back exactly");

        CascStorageRecord record;
        record.entry = makeIndexEntry(0x10, 0, 100, 200);
        record.archiveHash = "00";
        record.sourcePath = "archive";

        std::vector<CascStorageRecord> records;
        records.push_back(record);
        records.push_back(record);

        std::vector<CascIndexEntry> plan;
        size_t duplicates = 0;
        error.clear();

        expect(
            planCascStorageRecords(records, plan, duplicates, error) &&
                plan.size() == 1 && duplicates == 1,
            "Exact duplicate records collapse to one index entry");

        std::vector<CascStorageRecord> collision;
        CascStorageRecord colliderA;
        colliderA.entry = makeIndexEntry(0x20, 0, 100, 200);
        CascStorageRecord colliderB;
        colliderB.entry = makeIndexEntry(0x20, 0, 900, 200);
        collision.push_back(colliderA);
        collision.push_back(colliderB);
        error.clear();

        expect(
            !planCascStorageRecords(
                collision, plan, duplicates, error) &&
                error.find("collision") != std::string::npos,
            "EKey-prefix collision rejects the whole index build");

        std::vector<CascStorageRecord> conflict;
        CascStorageRecord conflictA;
        conflictA.entry = makeIndexEntry(0x30, 0, 100, 200);
        CascStorageRecord conflictB;
        conflictB.entry = makeIndexEntry(0x30, 0, 100, 201);
        conflict.push_back(conflictA);
        conflict.push_back(conflictB);
        error.clear();

        expect(
            !planCascStorageRecords(
                conflict, plan, duplicates, error),
            "Conflicting duplicate metadata is rejected");

        std::vector<CascStorageRecord> ordering;
        CascStorageRecord late;
        late.entry = makeIndexEntry(0x41, 2, 10, 5);
        CascStorageRecord early;
        early.entry = makeIndexEntry(0x51, 1, 500, 5);
        ordering.push_back(late);
        ordering.push_back(early);
        error.clear();

        expect(
            planCascStorageRecords(
                ordering, plan, duplicates, error) &&
                plan.size() == 2 && plan[0].archiveIndex == 1 &&
                plan[1].archiveIndex == 2,
            "Plan ordering is deterministic by archive and offset");
    }

    // Optional golden check: rebuild the real fixture's index files and
    // require byte identity. Skipped unless BFA_CASC_FIXTURE_BASELINE
    // points at a known-good storage.
    void testCascStorageFixtureGolden()
    {
        const char* root = std::getenv("BFA_CASC_FIXTURE_BASELINE");

        if (root == nullptr || root[0] == '\0')
        {
            std::cout << "[SKIP] Golden index check "
                         "(BFA_CASC_FIXTURE_BASELINE is not set)\n";
            return;
        }

        size_t compared = 0;
        size_t failed = 0;

        for (size_t bucket = 0; bucket < kCascBucketCount; ++bucket)
        {
            const std::string path = joinPath(
                joinPath(root, "Data/data"),
                cascIndexFileName(
                    static_cast<uint8_t>(bucket), kCascIndexVersion));
            std::vector<uint8_t> original;
            std::string error;

            if (!readFileWhole(path, original, error))
            {
                ++failed;
                continue;
            }

            std::vector<CascIndexEntry> entries;

            if (!parseCascIndexFile(
                    original, static_cast<uint8_t>(bucket), entries,
                    error))
            {
                ++failed;
                continue;
            }

            if (buildCascIndexFile(
                    static_cast<uint8_t>(bucket), entries) != original)
            {
                ++failed;
                continue;
            }

            ++compared;
        }

        expect(
            failed == 0 && compared == kCascBucketCount,
            "Rebuilt indexes are byte-identical to the real fixture");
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
    testEncodingTableParsing();
    testArchivePlanningAndRoutes();
    testMd5Utilities();
    testManifestRendering();
    testCliParsing();
    testFileBackend();
    testCascStorageWriter();
    testCascStorageFixtureGolden();
    testProgressReporter();
    testSyntheticRecordHeader();
    testRateEstimator();
    testOutputContract();
    testSyntheticManifest();

    std::cout << "\nPassed: " << passedCount
              << "\nFailed: " << failedCount << '\n';

    if (failedCount != 0)
        return 1;

    std::cout << "ALL CDN DOWNLOADER UNIT TESTS PASSED\n";
    return 0;
}
