// Test suite for the CDN tooling. One binary, section per test group.
//
// Offline groups run from synthetic fixtures built in-process plus the captured
// client index fixture. HTTP groups run only when a base URL is supplied
// (see tests/run_tests.sh, which starts tests/fixture_server.py).

#include "acquisition.hpp"
#include "acquisition_session.hpp"
#include "archive_index.hpp"
#include "archive_set.hpp"
#include "blte.hpp"
#include "cdn_endpoint.hpp"
#include "cdn_route.hpp"
#include "completeness.hpp"
#include "hash_utils.hpp"
#include "http_client.hpp"
#include "index_writer_v2.hpp"
#include "materialize.hpp"
#include "ngdp_source.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <zlib.h>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void check(bool condition, const char* file, int line,
        const char* expression)
    {
        ++g_checks;

        if (condition)
            return;

        ++g_failures;
        std::printf("FAIL %s:%d  %s\n", file, line, expression);
    }

#define CHECK(expression) check((expression), __FILE__, __LINE__, #expression)
#define CHECK_ERROR_CONTAINS(text, needle) \
    check((text).find(needle) != std::string::npos, __FILE__, __LINE__, \
        "error mentions \"" needle "\"")

    using namespace cdn_downloader;

    bool readFixturePath(
        const std::string& path,
        std::vector<uint8_t>& out);

    std::string keyToHex(const std::vector<uint8_t>& key)
    {
        std::string hex;
        static const char digits[] = "0123456789abcdef";

        for (size_t i = 0; i < key.size(); ++i)
        {
            hex.push_back(digits[(key[i] >> 4) & 0x0F]);
            hex.push_back(digits[key[i] & 0x0F]);
        }

        return hex;
    }

    // ------------------------------------------------------------- BLTE

    struct Frame
    {
        char mode;
        std::vector<uint8_t> payload;   // bytes after the mode byte
        uint32_t logicalSize;
    };

    std::vector<uint8_t> buildBlte(const std::vector<Frame>& frames)
    {
        std::vector<uint8_t> out;
        const uint32_t headerSize =
            static_cast<uint32_t>(12 + frames.size() * 24);

        out.push_back('B');
        out.push_back('L');
        out.push_back('T');
        out.push_back('E');
        out.push_back(static_cast<uint8_t>((headerSize >> 24) & 0xFF));
        out.push_back(static_cast<uint8_t>((headerSize >> 16) & 0xFF));
        out.push_back(static_cast<uint8_t>((headerSize >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>(headerSize & 0xFF));
        out.push_back(0x0F);
        out.push_back(0);
        out.push_back(0);
        out.push_back(static_cast<uint8_t>(frames.size() & 0xFF));

        std::vector<std::vector<uint8_t> > rawFrames;

        for (size_t i = 0; i < frames.size(); ++i)
        {
            std::vector<uint8_t> raw;
            raw.push_back(static_cast<uint8_t>(frames[i].mode));
            raw.insert(
                raw.end(), frames[i].payload.begin(),
                frames[i].payload.end());
            rawFrames.push_back(raw);

            const uint32_t encodedSize =
                static_cast<uint32_t>(raw.size());

            out.push_back(static_cast<uint8_t>((encodedSize >> 24) & 0xFF));
            out.push_back(static_cast<uint8_t>((encodedSize >> 16) & 0xFF));
            out.push_back(static_cast<uint8_t>((encodedSize >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>(encodedSize & 0xFF));

            const uint32_t logical = frames[i].logicalSize;
            out.push_back(static_cast<uint8_t>((logical >> 24) & 0xFF));
            out.push_back(static_cast<uint8_t>((logical >> 16) & 0xFF));
            out.push_back(static_cast<uint8_t>((logical >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>(logical & 0xFF));

            unsigned char digest[16];

            if (!computeMd5(raw, digest))
            {
                ++g_failures;
                std::printf("FAIL %s:%d md5 computation\n", __FILE__,
                    __LINE__);
                return out;
            }

            out.insert(out.end(), digest, digest + 16);
        }

        for (size_t i = 0; i < rawFrames.size(); ++i)
        {
            out.insert(
                out.end(), rawFrames[i].begin(), rawFrames[i].end());
        }

        return out;
    }

    std::vector<uint8_t> zlibCompress(const std::vector<uint8_t>& input)
    {
        uLongf bound = compressBound(
            static_cast<uLong>(input.size()));
        std::vector<uint8_t> out(bound);
        const int result = compress2(
            out.data(), &bound, input.data(),
            static_cast<uLong>(input.size()), Z_DEFAULT_COMPRESSION);

        if (result != Z_OK)
            return std::vector<uint8_t>();

        out.resize(bound);
        return out;
    }

    void testBlte()
    {
        std::printf("T1 BLTE framing\n");

        const std::vector<uint8_t> text(
            reinterpret_cast<const uint8_t*>("the quick brown fox"),
            reinterpret_cast<const uint8_t*>("the quick brown fox") + 19);

        // One compressed frame, 36-byte header.
        Frame compressed;
        compressed.mode = 'Z';
        compressed.payload = zlibCompress(text);
        compressed.logicalSize = static_cast<uint32_t>(text.size());

        std::vector<Frame> single;
        single.push_back(compressed);

        std::vector<uint8_t> encoded = buildBlte(single);
        CHECK(encoded.size() > 36);
        CHECK((encoded[4] << 8 | encoded[7]) == 0x0024);

        std::vector<uint8_t> decoded;
        std::string error;

        CHECK(decodeBlteBuffer(
                encoded, static_cast<long long>(text.size()), decoded,
                error));
        CHECK(decoded == text);

        // Two frames, 60-byte header.
        Frame raw;
        raw.mode = 'N';
        raw.payload = text;
        raw.logicalSize = static_cast<uint32_t>(text.size());

        std::vector<Frame> two;
        two.push_back(raw);
        two.push_back(compressed);

        encoded = buildBlte(two);
        CHECK((encoded[4] << 8 | encoded[7]) == 0x003C);

        decoded.clear();
        CHECK(decodeBlteBuffer(
                encoded,
                static_cast<long long>(text.size() * 2), decoded, error));
        CHECK(decoded.size() == text.size() * 2);

        // Truncated header is rejected.
        std::vector<uint8_t> truncated(encoded.begin(), encoded.begin() + 20);
        decoded.clear();
        CHECK(!decodeBlteBuffer(truncated, 10, decoded, error));

        // Unsupported frame mode is rejected explicitly.
        Frame encrypted;
        encrypted.mode = 'E';
        encrypted.payload.push_back(0x00);
        encrypted.logicalSize = 1;

        std::vector<Frame> unsupported;
        unsupported.push_back(encrypted);

        encoded = buildBlte(unsupported);
        decoded.clear();
        CHECK(!decodeBlteBuffer(encoded, 1, decoded, error));
        CHECK_ERROR_CONTAINS(error, "unsupported");

        // Frame hash mismatch is detected.
        encoded = buildBlte(single);
        encoded[encoded.size() - 1] ^= 0xFF;
        decoded.clear();
        CHECK(!decodeBlteBuffer(
                encoded, static_cast<long long>(text.size()), decoded,
                error));
        CHECK_ERROR_CONTAINS(error, "checksum");
    }

    // --------------------------------------------------- ARCHIVE INDEX

    struct RawEntry
    {
        std::vector<uint8_t> key;
        uint64_t size;
        uint64_t offset;
    };

    // Builds a one-block archive index in the dialect the reader verifies:
    // data block, TOC keys, TOC hashes, footer (rev 1, 8-byte footer hash).
    std::vector<uint8_t> buildArchiveIndex(
        const std::vector<RawEntry>& entries,
        uint8_t keyBytes,
        uint8_t sizeBytes,
        uint8_t offsetBytes)
    {
        const size_t blockSize = 4096;
        const size_t entrySize = keyBytes + sizeBytes + offsetBytes;
        const size_t perBlock = blockSize / entrySize;

        std::vector<uint8_t> block(blockSize, 0x00);
        size_t written = 0;

        for (size_t i = 0; i < entries.size() && i < perBlock; ++i)
        {
            const size_t at = i * entrySize;
            std::memcpy(block.data() + at, entries[i].key.data(), keyBytes);

            for (size_t b = 0; b < sizeBytes; ++b)
            {
                const unsigned shift =
                    static_cast<unsigned>(8 * (sizeBytes - 1 - b));
                block[at + keyBytes + b] =
                    static_cast<uint8_t>(
                        (entries[i].size >> shift) & 0xFF);
            }

            // offset field, big endian
            for (size_t b = 0; b < offsetBytes; ++b)
            {
                const unsigned shift =
                    static_cast<unsigned>(8 * (offsetBytes - 1 - b));
                block[at + keyBytes + sizeBytes + b] =
                    static_cast<uint8_t>(
                        (entries[i].offset >> shift) & 0xFF);
            }

            written = i + 1;
        }

        std::vector<uint8_t> out(block);

        // TOC keys: last ekey of the block.
        const std::vector<uint8_t>& lastKey = entries[written - 1].key;
        out.insert(out.end(), lastKey.begin(), lastKey.begin() + keyBytes);

        // TOC hashes: MD5(block) truncated to 8.
        unsigned char digest[16];
        computeMd5(block, digest);
        out.insert(out.end(), digest, digest + 8);

        // Footer.
        std::vector<uint8_t> footer;
        std::vector<uint8_t> tocHash(8, 0x5A);
        footer.insert(footer.end(), tocHash.begin(), tocHash.end());
        footer.push_back(1);              // formatRevision
        footer.push_back(0);              // flags0
        footer.push_back(0);              // flags1
        footer.push_back(4);              // blockSizeKBytes
        footer.push_back(offsetBytes);
        footer.push_back(sizeBytes);
        footer.push_back(keyBytes);
        footer.push_back(8);              // hashBytes

        std::vector<uint8_t> count;
        count.push_back(static_cast<uint8_t>(entries.size() & 0xFF));
        count.push_back(
            static_cast<uint8_t>((entries.size() >> 8) & 0xFF));
        count.push_back(
            static_cast<uint8_t>((entries.size() >> 16) & 0xFF));
        count.push_back(
            static_cast<uint8_t>((entries.size() >> 24) & 0xFF));
        footer.insert(footer.end(), count.begin(), count.end());

        std::vector<uint8_t> footerBody(
            footer.begin() + 8, footer.begin() + 20);
        footerBody.insert(footerBody.end(), 8, 0x00);

        unsigned char footerDigest[16];
        computeMd5(footerBody, footerDigest);
        footer.insert(footer.end(), footerDigest, footerDigest + 8);

        out.insert(out.end(), footer.begin(), footer.end());
        return out;
    }

    std::string md5Of(const std::vector<uint8_t>& data)
    {
        std::string hex;
        computeMd5Hex(data, hex);
        return hex;
    }

    void testArchiveIndex()
    {
        std::printf("T2 archive index\n");

        std::vector<RawEntry> entries;

        for (int i = 0; i < 3; ++i)
        {
            RawEntry entry;
            entry.key.assign(16, 0x00);
            entry.key[0] = static_cast<uint8_t>(0x10 + i);
            entry.key[1] = static_cast<uint8_t>(0xA0 + i);
            entry.size = 1000 + i;
            entry.offset = 5000 + i * 700;
            entries.push_back(entry);
        }

        std::vector<uint8_t> index4 =
            buildArchiveIndex(entries, 16, 4, 4);
        ArchiveIndexInfo info;
        std::string error;

        CHECK(parseAndVerifyArchiveIndex(index4, std::string(), info, error));
        CHECK(info.entries.size() == 3);
        CHECK(info.footer.offsetBytes == 4);
        CHECK(info.entries[2].archiveOffset == 6400);
        CHECK(info.entries[2].encodedSize == 1002);

        // Naming chain: MD5(footer) is the archive name.
        const std::string name = md5Of(
            std::vector<uint8_t>(
                index4.end() - 28, index4.end()));

        CHECK(parseAndVerifyArchiveIndex(index4, name, info, error));

        std::string wrong = name;
        wrong[0] = '0';
        if (name[0] == '0')
            wrong[0] = '1';

        CHECK(!parseAndVerifyArchiveIndex(index4, wrong, info, error));
        CHECK_ERROR_CONTAINS(error, "name");

        // Six-byte offsets, as used by merged group indexes.
        entries[0].offset = 9000000000ULL;
        std::vector<uint8_t> index6 =
            buildArchiveIndex(entries, 16, 4, 6);
        CHECK(parseAndVerifyArchiveIndex(index6, std::string(), info, error));
        CHECK(info.footer.offsetBytes == 6);
        CHECK(info.entries[0].archiveOffset == 9000000000ULL);

        // Truncated index is rejected.
        std::vector<uint8_t> truncated(
            index6.begin(), index6.end() - 4);
        CHECK(!parseAndVerifyArchiveIndex(
                truncated, std::string(), info, error));

        // Corrupted data block is rejected through its TOC hash.
        std::vector<uint8_t> corrupted(index4);
        corrupted[10] ^= 0xFF;
        CHECK(!parseAndVerifyArchiveIndex(
                corrupted, std::string(), info, error));
        CHECK_ERROR_CONTAINS(error, "checksum");
    }

    // -------------------------------------------- MERGED GROUP INDEX

    ArchiveSet makeArchiveSet(size_t archiveCount)
    {
        ArchiveSet set;

        for (size_t i = 0; i < archiveCount; ++i)
        {
            std::string ekey;
            char text[8];
            std::snprintf(text, sizeof(text), "%02x", static_cast<unsigned>(i));
            ekey = std::string(30, '0') + text;
            set.archives.push_back(ekey);
        }

        return set;
    }

    std::vector<RawEntry> makeGroupEntries(
        const std::vector<RawEntry>& perArchive)
    {
        std::vector<RawEntry> group;

        for (size_t i = 0; i < perArchive.size(); ++i)
        {
            RawEntry entry;
            entry.key = perArchive[i].key;
            entry.size = perArchive[i].size;
            entry.offset =
                (static_cast<uint64_t>(i) << 32) | perArchive[i].offset;
            group.push_back(entry);
        }

        return group;
    }

    void testGroupIndexAndResolver()
    {
        std::printf("T3/T9 merged group index and resolver\n");

        std::vector<RawEntry> perArchive;

        for (int i = 0; i < 3; ++i)
        {
            RawEntry entry;
            entry.key.assign(16, 0x00);
            entry.key[0] = static_cast<uint8_t>(0x20 + i);
            entry.size = 2000 + i;
            entry.offset = 100000 + i * 5000;
            perArchive.push_back(entry);
        }

        ArchiveSet set = makeArchiveSet(3);
        std::vector<uint8_t> archiveIndex =
            buildArchiveIndex(perArchive, 16, 4, 4);

        ArchiveIndexInfo info;
        std::string error;

        CHECK(parseAndVerifyArchiveIndex(
                archiveIndex, std::string(), info, error));

        ArchiveCatalog catalog(set);
        CHECK(catalog.addArchiveIndex(false, 0, info, error));
        CHECK(catalog.entryCount() == 3);

        // Group index over the same data: archive index in the high 16 bits.
        std::vector<RawEntry> group = makeGroupEntries(perArchive);
        std::vector<uint8_t> groupIndex =
            buildArchiveIndex(group, 16, 4, 6);

        std::vector<GroupIndexEntry> entries;
        CHECK(parseGroupIndex(groupIndex, false, set, entries, error));
        CHECK(entries.size() == 3);
        CHECK(entries[1].archiveIndex == 1);
        CHECK(entries[1].archiveOffset == 105000);
        CHECK(entries[1].decodedSize == 2001);

        size_t verified = 0;
        size_t unverified = 0;

        // Archives 1 and 2 are not registered yet, so only entry 0 may be
        // verified; the rest are unverified rather than failures.
        CHECK(catalog.crossCheckGroupEntries(
                false, entries, verified, unverified, error));
        CHECK(verified == 1);
        CHECK(unverified == 2);

        // An inconsistent group entry is rejected.
        group[0].offset = (static_cast<uint64_t>(0) << 32) | 999999;
        std::vector<uint8_t> badGroup =
            buildArchiveIndex(group, 16, 4, 6);

        std::vector<GroupIndexEntry> badEntries;
        CHECK(parseGroupIndex(badGroup, false, set, badEntries, error));
        CHECK(!catalog.crossCheckGroupEntries(
                false, badEntries, verified, unverified, error));
        CHECK_ERROR_CONTAINS(error, "disagrees");

        // Group entry pointing outside the archive set is rejected at parse.
        group = makeGroupEntries(perArchive);
        group[0].offset = (static_cast<uint64_t>(99) << 32) | 1234;
        std::vector<uint8_t> outOfRange =
            buildArchiveIndex(group, 16, 4, 6);

        std::vector<GroupIndexEntry> ignored;
        CHECK(!parseGroupIndex(outOfRange, false, set, ignored, error));
        CHECK_ERROR_CONTAINS(error, "outside");

        // Per-archive resolution works without any group index at all.
        ResolvedLocation location;
        CHECK(catalog.resolve(entries[2].ekeyHex, location, error));
        CHECK(location.archiveIndex == 0);
        CHECK(location.archiveOffset == 110000);
        CHECK(location.encodedSize == 2002);

        CHECK(!catalog.resolve(std::string(32, 'f'), location, error));
        CHECK_ERROR_CONTAINS(error, "not present");

        // Fragment bounds against a known archive size.
        catalog.setArchiveSize(false, 0, 110000 + 2002);
        CHECK(catalog.validateFragmentBounds(location, error));

        ResolvedLocation tooFar = location;
        tooFar.encodedSize = 999999;
        CHECK(!catalog.validateFragmentBounds(tooFar, error));
        CHECK_ERROR_CONTAINS(error, "past the archive size");
    }

    // ------------------------------------------------- GOLDEN V2 INDEX

    bool readFixture(
        const std::string& name,
        std::vector<uint8_t>& out)
    {
        const std::string path =
            std::string(TEST_FIXTURE_DIR) + "/" + name;
        std::ifstream stream(path.c_str(), std::ios::binary);

        if (!stream.is_open())
            return false;

        out.assign(
            (std::istreambuf_iterator<char>(stream)),
            std::istreambuf_iterator<char>());
        return true;
    }

    void testGoldenIndex()
    {
        std::printf("T4 V2 golden index\n");

        std::vector<uint8_t> golden;

        if (!readFixture("0200000009.idx", golden))
        {
            std::printf("SKIP T4: fixture 0200000009.idx not present\n");
            return;
        }

        CHECK(golden.size() == 65536);

        V2IndexInfo info;
        std::string error;

        CHECK(parseV2Index(golden, info, error));
        CHECK(info.parameters.indexVersion == 7);
        CHECK(info.parameters.bucketIndex == 2);
        CHECK(info.parameters.extraBytes == 0);
        CHECK(info.parameters.encodedSizeLength == 4);
        CHECK(info.parameters.storageOffsetLength == 5);
        CHECK(info.parameters.ekeyLength == 9);
        CHECK(info.parameters.fileOffsetBits == 30);
        CHECK(info.parameters.segmentSize == 0x000000FFC0000000ULL);
        CHECK(info.entries.size() == 1234);
        CHECK(info.entryBlockSize == 1234 * 18);

        // Entry decoding: little-endian size, 5-byte big-endian position.
        CHECK(info.entries[0].encodedSize == 11094);
        CHECK(info.entries[0].segment == 1);
        CHECK(info.entries[0].offsetInSegment == 143281782);

        size_t totalBytes = 0;

        for (size_t i = 0; i < info.entries.size(); ++i)
            totalBytes += info.entries[i].encodedSize;

        CHECK(totalBytes == 74783947);

        // Round trip: rebuild from the parsed entries and require identical
        // bytes, which proves the header, both guards, the entry encoding and
        // the padding all match the client's own output.
        std::vector<uint8_t> rebuilt;
        CHECK(buildV2Index(info.parameters, info.entries, rebuilt, error));
        CHECK(rebuilt.size() == golden.size());
        CHECK(rebuilt == golden);

        // Corruption is detected: flip one entry byte.
        std::vector<uint8_t> corrupted(golden);
        corrupted[0x30] ^= 0x01;
        V2IndexInfo ignored;
        CHECK(!parseV2Index(corrupted, ignored, error));
        CHECK_ERROR_CONTAINS(error, "hash mismatch");

        // Non-zero bytes after the entry block are rejected.
        std::vector<uint8_t> trailing(golden);
        trailing[golden.size() - 1] = 0x7F;
        CHECK(!parseV2Index(trailing, ignored, error));
        CHECK_ERROR_CONTAINS(error, "non-zero");
    }

    void testIndexWriterRules()
    {
        std::printf("T10 index writer rejection rules\n");

        V2IndexParameters parameters = defaultV2IndexParameters();
        parameters.bucketIndex = 3;

        std::vector<V2IndexEntry> entries;
        V2IndexEntry first;
        std::memset(first.key, 0, sizeof(first.key));
        first.key[0] = 0x11;
        first.segment = 0;
        first.offsetInSegment = 4096;
        first.encodedSize = 512;
        entries.push_back(first);

        std::vector<uint8_t> bytes;
        std::string error;

        CHECK(buildV2Index(parameters, entries, bytes, error));
        CHECK(bytes.size() == 65536);

        // Duplicate keys are legal: truncation to 9 bytes collides, and the
        // captured fixture has two such pairs. Order, not uniqueness, is what
        // the format enforces.
        std::vector<V2IndexEntry> duplicate = entries;
        duplicate.push_back(first);
        CHECK(buildV2Index(parameters, duplicate, bytes, error));

        // Out-of-order keys are rejected.
        std::vector<V2IndexEntry> unordered = entries;
        V2IndexEntry earlier;
        std::memset(earlier.key, 0, sizeof(earlier.key));
        earlier.key[0] = 0x05;
        earlier.offsetInSegment = 0;
        earlier.segment = 0;
        earlier.encodedSize = 16;
        unordered.insert(unordered.begin(), earlier);
        unordered[0] = entries[0];
        unordered[1] = earlier;
        CHECK(!buildV2Index(parameters, unordered, bytes, error));
        CHECK_ERROR_CONTAINS(error, "descending");

        // Offset beyond fileOffsetBits is rejected.
        std::vector<V2IndexEntry> tooFar = entries;
        tooFar[0].offsetInSegment = 0x40000000u;
        CHECK(!buildV2Index(parameters, tooFar, bytes, error));
        CHECK_ERROR_CONTAINS(error, "fileOffsetBits");

        // fileOffsetBits outside 1..32 is rejected.
        V2IndexParameters narrow = defaultV2IndexParameters();
        narrow.fileOffsetBits = 33;
        CHECK(!buildV2Index(narrow, entries, bytes, error));
        CHECK_ERROR_CONTAINS(error, "fileOffsetBits");

        // Determinism: identical input yields identical bytes.
        std::vector<uint8_t> bytesA;
        std::vector<uint8_t> bytesB;
        CHECK(buildV2Index(parameters, entries, bytesA, error));
        CHECK(buildV2Index(parameters, entries, bytesB, error));
        CHECK(bytesA == bytesB);

        // More entries than one page holds is an explicit refusal.
        std::vector<V2IndexEntry> many;
        const size_t capacity = (65536 - 40) / 18;

        for (size_t i = 0; i <= capacity; ++i)
        {
            V2IndexEntry entry;
            std::memset(entry.key, 0, sizeof(entry.key));
            entry.key[0] = static_cast<uint8_t>((i >> 16) & 0xFF);
            entry.key[1] = static_cast<uint8_t>((i >> 8) & 0xFF);
            entry.key[2] = static_cast<uint8_t>(i & 0xFF);
            entry.segment = 0;
            entry.offsetInSegment = static_cast<uint32_t>(i * 100);
            entry.encodedSize = 100;
            many.push_back(entry);
        }

        CHECK(!buildV2Index(parameters, many, bytes, error));
        CHECK_ERROR_CONTAINS(error, "multi-page");

        // File naming matches what the client writes.
        CHECK(v2IndexFileName(2, 9) == "0200000009.idx");
        CHECK(v2IndexFileName(0, 10) == "000000000a.idx");
    }

    // ------------------------------------------------ ENDPOINT SCANNING

    std::vector<uint8_t> textImage(const std::string& text)
    {
        std::vector<uint8_t> image(32, 0x00);
        image.insert(image.end(), text.begin(), text.end());
        image.push_back(0x00);
        return image;
    }

    void testEndpointScan()
    {
        std::printf("T6 executable template scanning\n");

        std::vector<uint8_t> image = textImage(
            "http://cdn.example/63704/%s/%s/%s");
        const std::string configTemplate =
            "http://%s/%s/config/%c%c/%c%c/%s";
        image.insert(
            image.end(), configTemplate.begin(), configTemplate.end());

        CdnEndpointProfile profile;
        std::string detail;

        CHECK(scanCdnEndpoints(image, profile, detail) ==
            EndpointScanStatus::Found);
        CHECK(profile.objectBaseTemplate ==
            "http://cdn.example/63704/%s/%s/%s");
        CHECK(profile.buildId == "63704");
        CHECK(profile.configBaseTemplate ==
            "http://%s/%s/config/%c%c/%c%c/%s");
        CHECK(!profile.hasLegacyDiscovery);

        // Legacy 8.x discovery URLs are still recognised.
        std::vector<uint8_t> legacy = textImage(
            "http://WOW-CDN.EXAMPLE/versions/35662");
        std::string legacyCdns = "http://WOW-CDN.EXAMPLE/cdns/35662";
        legacy.insert(legacy.end(), legacyCdns.begin(), legacyCdns.end());

        CdnEndpointProfile legacyProfile;
        CHECK(scanCdnEndpoints(legacy, legacyProfile, detail) ==
            EndpointScanStatus::Found);
        CHECK(legacyProfile.hasLegacyDiscovery);
        CHECK(legacyProfile.versionsUrl ==
            "http://WOW-CDN.EXAMPLE/versions/35662");

        // Template-like string with the wrong conversion count: malformed.
        std::vector<uint8_t> malformed = textImage(
            "http://cdn.example/63704/%s/%s");
        CdnEndpointProfile malformedProfile;
        CHECK(scanCdnEndpoints(malformed, malformedProfile, detail) ==
            EndpointScanStatus::Malformed);
        CHECK(!detail.empty());

        // Nothing endpoint-like at all: missing.
        std::vector<uint8_t> empty(4096, 0x00);
        CdnEndpointProfile emptyProfile;
        CHECK(scanCdnEndpoints(empty, emptyProfile, detail) ==
            EndpointScanStatus::Missing);

        // Expansion.
        std::string url;
        std::string error;
        const std::string hash =
            "0017a402f556fbece46c38dc431a2c9b";

        CHECK(expandObjectUrl(
                "http://cdn.example/63704/%s/%s/%s", "tpr/wow", hash,
                url, error));
        CHECK(url ==
            "http://cdn.example/63704/tpr/wow/00/17/" + hash);

        CHECK(expandConfigUrl(
                "http://%s/%s/config/%c%c/%c%c/%s", "cdn.example",
                "tpr/wow", hash, url, error));
        CHECK(url ==
            "http://cdn.example/tpr/wow/config/00/17/" + hash);

        CHECK(!expandObjectUrl(
                "http://cdn.example/%s", "tpr/wow", hash, url, error));
    }

    // ------------------------------------------------------- ROUTES

    void testRoutes()
    {
        std::printf("T6b route construction\n");

        CdnRoute standard = CdnRoute::forPath("tpr/wow");
        std::string error;
        CHECK(standard.validate(error));

        CHECK(standard.configUrl(
                "http://host:91", "84de191d3233a2b0a75b5bad9de8e0ea") ==
            "http://host:91/tpr/wow/config/84/de/"
            "84de191d3233a2b0a75b5bad9de8e0ea");

        CHECK(standard.objectUrl(
                "http://host:91/", "0017a402f556fbece46c38dc431a2c9b",
                false, true) ==
            "http://host:91/tpr/wow/data/00/17/"
            "0017a402f556fbece46c38dc431a2c9b.index");

        CdnRoute legacy = CdnRoute::legacyBfa();
        CHECK(legacy.validate(error));
        CHECK(legacy.objectUrl(
                "http://host", "0017a402f556fbece46c38dc431a2c9b",
                false, false) ==
            "http://host/cdn/data/00/17/0017a402f556fbece46c38dc431a2c9b");
        CHECK(legacy.objectUrl(
                "http://host", "0017a402f556fbece46c38dc431a2c9b",
                true, true) ==
            "http://host/cdn/patch/00/17/"
            "0017a402f556fbece46c38dc431a2c9b.index");

        CdnRoute invalid = standard;
        invalid.objectPrefix = "/data";
        CHECK(!invalid.validate(error));
        CHECK_ERROR_CONTAINS(error, "must not start");
    }

    // -------------------------------------------------- COMPLETENESS

    void testCompleteness()
    {
        std::printf("T13 completeness states\n");

        std::vector<RequiredObject> complete;

        const char* names[3] = { "root", "encoding", "install" };

        for (int i = 0; i < 3; ++i)
        {
            RequiredObject object;
            object.name = names[i];
            object.present = true;
            object.validated = true;
            complete.push_back(object);
        }

        CompletenessReport report =
            evaluateCompleteness(complete, 10, 10);
        CHECK(report.state == SourceCompleteness::Complete);

        // Missing object: partial.
        std::vector<RequiredObject> partial = complete;
        partial[1].present = false;
        report = evaluateCompleteness(partial, 10, 10);
        CHECK(report.state == SourceCompleteness::Partial);
        CHECK(report.missing.size() == 1);
        CHECK_ERROR_CONTAINS(report.missing[0], "encoding");

        // Present but failing validation: invalid, not partial.
        std::vector<RequiredObject> invalid = complete;
        invalid[2].validated = false;
        invalid[2].detail = "hash mismatch";
        report = evaluateCompleteness(invalid, 10, 10);
        CHECK(report.state == SourceCompleteness::Invalid);
        CHECK(report.invalid.size() == 1);

        // No archive payloads although archives are listed: partial.
        report = evaluateCompleteness(complete, 10, 0);
        CHECK(report.state == SourceCompleteness::Partial);

        // Fewer archives than listed: partial.
        report = evaluateCompleteness(complete, 10, 3);
        CHECK(report.state == SourceCompleteness::Partial);
        CHECK_ERROR_CONTAINS(report.summary, "3 of 10");

        // Nothing expected: complete.
        report = evaluateCompleteness(complete, 0, 0);
        CHECK(report.state == SourceCompleteness::Complete);
    }

    // ------------------------------------- T12 REAL ARTIFACT TRIPLES

    void testCapturedTriples()
    {
        std::printf("T12 captured triple verification\n");

        const char* clientRoot = std::getenv("CLIENT_DIR");

        if (clientRoot == NULL)
        {
            std::printf(
                "SKIP T12: set CLIENT_DIR to a captured client to run "
                "this check\n");
            return;
        }

        std::string root(clientRoot);
        std::vector<uint8_t> groupIndex;

        if (!readFixturePath(
                root + "/Data/indices/"
                "347b6a33dec2b1a4c049816fa9fb962e.index", groupIndex))
        {
            std::printf("SKIP T12: merged group index not present\n");
            return;
        }

        ArchiveIndexInfo info;
        std::string error;
        CHECK(parseAndVerifyArchiveIndex(
                groupIndex, std::string(), info, error));

        // The three triples recorded in Phase Three.
        struct Triple
        {
            const char* ekey;
            uint16_t archiveIndex;
            uint32_t offset;
        };

        Triple triples[3];
        triples[0].ekey = "00000240fe1deec96c243471293ff330";
        triples[0].archiveIndex = 348;
        triples[0].offset = 31040866;
        triples[1].ekey = "000003bafc39011c91accae47b94fb2d";
        triples[1].archiveIndex = 134;
        triples[1].offset = 239133807;
        triples[2].ekey = "000004fbdb2cf397d47e477728aa70f2";
        triples[2].archiveIndex = 7;
        triples[2].offset = 236234436;

        int found = 0;

        for (int t = 0; t < 3; ++t)
        {
            for (size_t i = 0; i < info.entries.size(); ++i)
            {
                std::string keyHex = keyToHex(info.entries[i].key);

                if (keyHex != triples[t].ekey)
                    continue;

                const uint64_t position = info.entries[i].archiveOffset;
                const uint16_t archiveIndex =
                    static_cast<uint16_t>(position >> 32);
                const uint32_t offset =
                    static_cast<uint32_t>(position & 0xFFFFFFFFULL);

                CHECK(archiveIndex == triples[t].archiveIndex);
                CHECK(offset == triples[t].offset);
                ++found;
                break;
            }
        }

        CHECK(found == 3);
    }

    // ------------------------------------------------------- HTTP

    void testHttp(const std::string& base)
    {
        std::printf("T5/T7 HTTP source and redirects\n");

        std::string versionsText;
        std::string cdnsText;
        std::string error;

        CHECK(loadVersionsAndCdns(
                ConfigSourceKind::Http, base + "/versions", 10,
                versionsText, cdnsText, error));
        CHECK(!versionsText.empty());
        CHECK(!cdnsText.empty());

        std::vector<VersionsRow> rows;

        CHECK(parseVersionsTsv(versionsText, rows, error));
        CHECK(rows.size() == 1);
        CHECK(rows[0].buildId == "63704");

        std::vector<CdnsRow> cdnsRows;

        CHECK(parseCdnsTsv(cdnsText, cdnsRows, error));
        CHECK(cdnsRows.size() == 1);
        CHECK(cdnsRows[0].path == "tpr/wow");

        // Parity: the same bytes loaded through the local-directory source
        // must produce identical parser results.
        const char* tempRoot = std::getenv("TMPDIR");
        std::string directory = "/tmp";
        if (tempRoot != NULL)
            directory = tempRoot;
        directory += "/cdn-parity";

#ifdef _WIN32
        std::printf("SKIP T5 parity: local-directory parity needs POSIX\n");
#else
        mkdir(directory.c_str(), 0700);

        {
            std::ofstream versionsFile(
                (directory + "/versions").c_str(), std::ios::binary);
            versionsFile << versionsText;
            std::ofstream cdnsFile(
                (directory + "/cdns").c_str(), std::ios::binary);
            cdnsFile << cdnsText;
        }

        std::string localVersions;
        std::string localCdns;

        CHECK(loadVersionsAndCdns(
                ConfigSourceKind::LocalDirectory, directory, 10,
                localVersions, localCdns, error));
        CHECK(localVersions == versionsText);
        CHECK(localCdns == cdnsText);

        std::vector<VersionsRow> localRows;
        std::vector<CdnsRow> localCdnsRows;

        CHECK(parseVersionsTsv(localVersions, localRows, error));
        CHECK(localRows.size() == rows.size());
        CHECK(localRows[0].buildConfig == rows[0].buildConfig);
        CHECK(localRows[0].cdnConfig == rows[0].cdnConfig);
        CHECK(localRows[0].productConfig == rows[0].productConfig);

        CHECK(parseCdnsTsv(localCdns, localCdnsRows, error));
        CHECK(localCdnsRows.size() == cdnsRows.size());
        CHECK(localCdnsRows[0].path == cdnsRows[0].path);
#endif

        // Two consecutive redirects must be followed, and the Range request
        // preserved across them.
        HttpRequestOptions options;
        options.timeoutSeconds = 10;
        options.hasRange = true;
        options.rangeStart = 0;
        options.rangeEnd = 3;

        HttpResult result;
        std::vector<uint8_t> body;

        CHECK(httpGetToBuffer(
                base + "/redirect/object", options, result, body, 64,
                error));
        CHECK(body.size() == 4);
        CHECK(result.finalUrl.find("/tpr/wow/data/") != std::string::npos);

        // Redirect loop is rejected rather than followed forever.
        body.clear();
        CHECK(!httpGetToBuffer(
                base + "/loop/a", options, result, body, 64, error));
        CHECK_ERROR_CONTAINS(error, "too many redirects");

        // Missing object reports the status.
        body.clear();
        CHECK(!httpGetToBuffer(
                base + "/tpr/wow/data/ff/ff/ffff", options, result, body,
                64, error));
        CHECK(result.status == 404);
    }

    bool readFixturePath(
        const std::string& path,
        std::vector<uint8_t>& out)
    {
        std::ifstream stream(path.c_str(), std::ios::binary);

        if (!stream.is_open())
            return false;

        out.assign(
            (std::istreambuf_iterator<char>(stream)),
            std::istreambuf_iterator<char>());
        return true;
    }
}


    std::string scratchDirectory(const char* leaf)
    {
        const char* tempRoot = std::getenv("TMPDIR");
        std::string directory = "/tmp";
        if (tempRoot != NULL)
            directory = tempRoot;
        directory += "/";
        directory += leaf;
        directory += ".";
        directory += std::to_string(static_cast<long>(getpid()));
        mkdir(directory.c_str(), 0700);
        return directory;
    }

    void writeText(const std::string& path, const std::string& text)
    {
        std::ofstream stream(path.c_str(), std::ios::binary | std::ios::trunc);
        stream << text;
    }

    void testAcquisitionValidation()
    {
        std::printf("AP BLTE validation (offline)\n");

        const std::vector<uint8_t> text(
            reinterpret_cast<const uint8_t*>("acquisition-fixture"),
            reinterpret_cast<const uint8_t*>("acquisition-fixture") + 19);

        Frame compressed;
        compressed.mode = 'Z';
        compressed.payload = zlibCompress(text);
        compressed.logicalSize = static_cast<uint32_t>(text.size());

        std::vector<Frame> one;
        one.push_back(compressed);

        std::vector<uint8_t> blob = buildBlte(one);
        uint64_t decoded = 0;
        std::string error;

        CHECK(validateBlteBytes(blob, decoded, error));
        CHECK(decoded == text.size());

        // Raw frame variant.
        Frame raw;
        raw.mode = 'N';
        raw.payload = text;
        raw.logicalSize = static_cast<uint32_t>(text.size());

        std::vector<Frame> rawOnly;
        rawOnly.push_back(raw);

        blob = buildBlte(rawOnly);
        CHECK(validateBlteBytes(blob, decoded, error));
        CHECK(decoded == text.size());

        // Not BLTE at all.
        std::vector<uint8_t> notBlte(64, 0x41);
        CHECK(!validateBlteBytes(notBlte, decoded, error));
        CHECK_ERROR_CONTAINS(error, "BLTE");

        // Corrupted frame payload breaks the frame hash.
        blob = buildBlte(one);
        blob[blob.size() - 1] ^= 0xFF;
        CHECK(!validateBlteBytes(blob, decoded, error));
    }

    void testMaterialization()
    {
        std::printf("MT materialization\n");

        const std::string root = scratchDirectory("cdn-materialize");
        const std::string source = root + "/source.bin";
        writeText(source, "materialized-content");

        std::string error;
        CHECK(validateRelativePath("Data/indices/aa.index", error));
        CHECK(!validateRelativePath("/etc/passwd", error));
        CHECK_ERROR_CONTAINS(error, "absolute");
        CHECK(!validateRelativePath("../../escape", error));
        CHECK_ERROR_CONTAINS(error, "traversal");
        CHECK(!validateRelativePath("Data//x", error));
        CHECK_ERROR_CONTAINS(error, "empty component");
        CHECK(!validateRelativePath("C:/windows", error));
        CHECK_ERROR_CONTAINS(error, "drive-letter");

        CHECK(indexInstallPath(std::string(32, 'a')) ==
            "Data/indices/" + std::string(32, 'a') + ".index");
        CHECK(configInstallPath("84de191d3233a2b0a75b5bad9de8e0ea") ==
            "Data/config/84/de/84de191d3233a2b0a75b5bad9de8e0ea");
        CHECK(indexInstallPath("short").empty());

        std::vector<MaterializeItem> items;
        MaterializeItem good;
        good.logicalName = "index-aa";
        good.sourcePath = source;
        good.relativePath = "Data/indices/aa.index";
        items.push_back(good);

        const std::string out = root + "/install";
        MaterializeReport report = materialize(items, out, false);
        CHECK(report.state == SourceCompleteness::Complete);
        CHECK(report.written == 1);

        // Second run: identical content is skipped, not rewritten.
        report = materialize(items, out, false);
        CHECK(report.state == SourceCompleteness::Complete);
        CHECK(report.skipped == 1);
        CHECK(report.written == 0);

        // Unresolved mapping -> PARTIAL, nothing invented.
        MaterializeItem unmapped;
        unmapped.logicalName = "archive-payload";
        unmapped.sourcePath = source;
        items.push_back(unmapped);
        report = materialize(items, out, false);
        CHECK(report.state == SourceCompleteness::Partial);
        CHECK(report.unresolved == 1);

        // Missing source -> INVALID.
        std::vector<MaterializeItem> broken;
        MaterializeItem missing;
        missing.logicalName = "missing";
        missing.sourcePath = root + "/does-not-exist";
        missing.relativePath = "Data/x";
        broken.push_back(missing);
        report = materialize(broken, out, false);
        CHECK(report.state == SourceCompleteness::Invalid);

        // Traversal attempt is refused and never written.
        std::vector<MaterializeItem> unsafe;
        MaterializeItem escape;
        escape.logicalName = "escape";
        escape.sourcePath = source;
        escape.relativePath = "../escaped";
        unsafe.push_back(escape);
        report = materialize(unsafe, out, false);
        CHECK(report.state == SourceCompleteness::Invalid);

        std::vector<uint8_t> escaped;
        CHECK(!readFixturePath(root + "/escaped", escaped));
    }

    void testAcquisitionHttp(const std::string& base)
    {
        std::printf("AP acquisition over HTTP\n");

        HttpRequestOptions options;
        options.timeoutSeconds = 10;

        // Whole object.
        AcquireRequest whole;
        whole.url = base + "/tpr/wow/data/00/17/0017a402f556fbece46c38dc431a2c9b";
        whole.maxAttempts = 1;

        std::vector<uint8_t> bytes;
        AcquireResult result;
        CHECK(acquireObject(whole, options, bytes, result));
        CHECK(result.status == AcquireStatus::Acquired);
        CHECK(result.blteVerified);
        CHECK(result.bytes == bytes.size());

        // Range acquisition of a complete BLTE block at a non-zero offset:
        // the two-block object concatenates two blocks, so fetching the second
        // exercises Range and integrity validation together.
        const uint64_t blockSize = bytes.size();

        AcquireRequest slice;
        slice.url = base + "/two-block/object";
        slice.useRange = true;
        slice.offset = blockSize;
        slice.length = blockSize;
        slice.maxAttempts = 1;

        bytes.clear();
        CHECK(acquireObject(slice, options, bytes, result));
        CHECK(bytes.size() == blockSize);
        CHECK(result.rangeHonoured);
        CHECK(result.blteVerified);

        // Missing object.
        AcquireRequest missing;
        missing.url = base + "/tpr/wow/data/ff/ff/ffff";
        missing.maxAttempts = 1;
        bytes.clear();
        CHECK(!acquireObject(missing, options, bytes, result));
        CHECK(result.status == AcquireStatus::NotFound);

        // Server error with bounded retry: two 500s then success.
        AcquireRequest flaky;
        flaky.url = base + "/flaky/object";
        flaky.maxAttempts = 3;
        flaky.length = 0;
        bytes.clear();
        CHECK(acquireObject(flaky, options, bytes, result));
        CHECK(result.attempts == 3);

        // Retries are bounded: a permanently failing endpoint stops after the
        // configured number of attempts instead of looping.
        AcquireRequest hopeless;
        hopeless.url = base + "/always500/object";
        hopeless.maxAttempts = 2;
        bytes.clear();
        CHECK(!acquireObject(hopeless, options, bytes, result));
        CHECK(result.status == AcquireStatus::TransportFailure);
        CHECK(result.attempts == 2);

        // Truncated body: ask for more bytes than the object holds.
        AcquireRequest truncated;
        truncated.url = base + "/short/object";
        truncated.useRange = true;
        truncated.offset = 0;
        truncated.length = 400;
        truncated.maxAttempts = 1;
        bytes.clear();
        CHECK(!acquireObject(truncated, options, bytes, result));
        CHECK(result.status == AcquireStatus::InvalidResponse);

        // Redirect followed to a valid object.
        AcquireRequest redirected;
        redirected.url = base + "/redirect/object";
        redirected.maxAttempts = 1;
        bytes.clear();
        CHECK(acquireObject(redirected, options, bytes, result));
        CHECK(result.finalUrl.find("/tpr/wow/data/") != std::string::npos);

        // Non-BLTE payload is an integrity failure, not a success.
        AcquireRequest garbage;
        garbage.url = base + "/garbage/object";
        garbage.maxAttempts = 1;
        bytes.clear();
        CHECK(!acquireObject(garbage, options, bytes, result));
        CHECK(result.status == AcquireStatus::IntegrityFailure);

        // Atomic write to a file, then a resumed run reports it as valid.
        const std::string out = scratchDirectory("cdn-acquire");
        const std::string destination = out + "/data/blob.bin";

        AcquireResult fileResult;
        CHECK(acquireObjectToFile(whole, options, destination, fileResult));
        CHECK(fileResult.status == AcquireStatus::Acquired);

        CHECK(acquireObjectToFile(whole, options, destination, fileResult));
        CHECK(fileResult.status == AcquireStatus::ExistingValid);

        // A failed acquisition leaves no complete-looking file behind.
        const std::string absent = out + "/data/absent.bin";
        CHECK(!acquireObjectToFile(
                missing, options, absent, fileResult));
        std::vector<uint8_t> leftover;
        CHECK(!readFixturePath(absent, leftover));
    }

    void testSessionHttp(const std::string& base)
    {
        std::printf("C acquisition session\n");

        HttpRequestOptions options;
        options.timeoutSeconds = 10;

        const std::string hash = "0017a402f556fbece46c38dc431a2c9b";
        const std::string out = scratchDirectory("cdn-session");

        SessionObject good;
        good.name = "index-" + hash;
        good.url = base + "/tpr/wow/data/00/17/" + hash + ".index";
        good.relativePath = indexInstallPath(hash);

        SessionObject other = good;
        other.name = "index-other";
        other.url = base + "/tpr/wow/data/00/3b/003b147730a109e3a480d32a54280955.index";
        other.relativePath =
            indexInstallPath("003b147730a109e3a480d32a54280955");

        SessionObject missing;
        missing.name = "index-missing";
        missing.url = base + "/tpr/wow/data/ff/ff/ffff.index";
        missing.relativePath = indexInstallPath(std::string(32, 'f'));

        // All present -> COMPLETE.
        AcquisitionSession session(out, options);
        session.setMaxAttempts(1);
        session.addObject(good);
        session.addObject(other);
        CHECK(session.run());
        CHECK(session.report().state == SourceCompleteness::Complete);
        CHECK(session.report().acquired == 2);

        // Resume: same targets now report existing-valid and stay COMPLETE.
        AcquisitionSession resumed(out, options);
        resumed.setMaxAttempts(1);
        resumed.addObject(good);
        resumed.addObject(other);
        CHECK(resumed.run());
        CHECK(resumed.report().skipped == 2);
        CHECK(resumed.report().acquired == 0);

        // A missing required object -> PARTIAL, never COMPLETE.
        AcquisitionSession partial(out, options);
        partial.setMaxAttempts(1);
        partial.addObject(good);
        partial.addObject(missing);
        CHECK(!partial.run());
        CHECK(partial.report().state == SourceCompleteness::Partial);
        CHECK(partial.report().unresolved == 1);

        // An unmapped object is unresolved, not silently placed.
        SessionObject unmapped;
        unmapped.name = "payload";
        unmapped.url = base + "/tpr/wow/data/00/17/" + hash;
        AcquisitionSession unmappedSession(out, options);
        unmappedSession.setMaxAttempts(1);
        unmappedSession.addObject(unmapped);
        CHECK(!unmappedSession.run());
        CHECK(unmappedSession.report().state == SourceCompleteness::Partial);

        // Corrupt content -> INVALID, not PARTIAL.
        SessionObject corrupt;
        corrupt.name = "corrupt";
        corrupt.url = base + "/garbage/object";
        corrupt.relativePath = indexInstallPath(std::string(32, 'e'));
        AcquisitionSession invalid(out, options);
        invalid.setMaxAttempts(1);
        invalid.addObject(corrupt);
        CHECK(!invalid.run());
        CHECK(invalid.report().state == SourceCompleteness::Invalid);
    }

int main(int argc, char** argv)
{
    std::string httpBase;

    for (int i = 1; i < argc; ++i)
    {
        const std::string argument(argv[i]);

        if (argument == "--http" && i + 1 < argc)
            httpBase = argv[++i];
    }

    testBlte();
    testArchiveIndex();
    testGroupIndexAndResolver();
    testGoldenIndex();
    testIndexWriterRules();
    testEndpointScan();
    testRoutes();
    testCompleteness();
    testAcquisitionValidation();
    testMaterialization();
    testCapturedTriples();

    if (!httpBase.empty())
    {
        testHttp(httpBase);
        testAcquisitionHttp(httpBase);
        testSessionHttp(httpBase);
    }

    std::printf("\nchecks: %d, failures: %d\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
