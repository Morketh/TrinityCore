#include "casc_storage.hpp"

#include "blte.hpp"
#include "casc_index.hpp"
#include "encoding_table.hpp"
#include "file_backend.hpp"
#include "hash_utils.hpp"
#include "http_client.hpp"
#include "jenkins_hash.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <sstream>

namespace bfa_cdn_downloader
{
    namespace
    {
        const uint32_t kCascHeaderBlockSize = 16;
        const size_t kCascHeaderPadding = 8;
        const unsigned long long kCascRecordChunk = 1024 * 1024;
        const uint32_t kCascBlteDelta = 0x1E;

        std::string hexEncode(const uint8_t* data, size_t size)
        {
            static const char digits[] = "0123456789abcdef";
            std::string out;
            out.reserve(size * 2);

            for (size_t i = 0; i < size; ++i)
            {
                out.push_back(digits[data[i] >> 4]);
                out.push_back(digits[data[i] & 0x0F]);
            }

            return out;
        }

        std::string hexPairPath(const std::string& hash)
        {
            if (hash.size() < 4)
                return hash;

            return hash.substr(0, 2) + "/" + hash.substr(2, 2) + "/" + hash;
        }

        bool startsWith(const std::string& text, const std::string& prefix)
        {
            return text.compare(0, prefix.size(), prefix) == 0;
        }

        bool decodeHex(
            const std::string& text,
            std::vector<uint8_t>& bytesOut)
        {
            if (text.size() % 2 != 0)
                return false;

            bytesOut.clear();
            bytesOut.reserve(text.size() / 2);

            for (size_t i = 0; i < text.size(); i += 2)
            {
                int high = 0;
                int low = 0;

                for (size_t half = 0; half < 2; ++half)
                {
                    const char digit = text[i + half];
                    int value = -1;

                    if (digit >= '0' && digit <= '9')
                        value = digit - '0';
                    else if (digit >= 'a' && digit <= 'f')
                        value = digit - 'a' + 10;
                    else if (digit >= 'A' && digit <= 'F')
                        value = digit - 'A' + 10;

                    if (value < 0)
                        return false;

                    if (half == 0)
                        high = value;
                    else
                        low = value;
                }

                bytesOut.push_back(
                    static_cast<uint8_t>((high << 4) | low));
            }

            return true;
        }

        void putU32LE(std::vector<uint8_t>& out, uint32_t value)
        {
            out.push_back(static_cast<uint8_t>(value & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
        }

        void putU64LE(std::vector<uint8_t>& out, uint64_t value)
        {
            for (size_t i = 0; i < 8; ++i)
            {
                out.push_back(
                    static_cast<uint8_t>((value >> (i * 8)) & 0xFF));
            }
        }

        void putU40BE(std::vector<uint8_t>& out, uint64_t value)
        {
            for (size_t i = 0; i < 5; ++i)
            {
                const uint8_t byte = static_cast<uint8_t>(
                    (value >> ((4 - i) * 8)) & 0xFF);
                out.push_back(byte);
            }
        }

        uint64_t storageOffsetOf(const CascIndexEntry& entry)
        {
            return (static_cast<uint64_t>(entry.archiveIndex) <<
                kCascFileOffsetBits) |
                static_cast<uint64_t>(entry.archiveOffset);
        }

        std::string keyString(const CascIndexEntry& entry)
        {
            return std::string(
                reinterpret_cast<const char*>(entry.key),
                kCascIndexKeyLength);
        }

        std::string keyHex(const CascIndexEntry& entry)
        {
            return toHexLower(entry.key, kCascIndexKeyLength);
        }

        std::string describeEntry(const CascIndexEntry& entry)
        {
            std::ostringstream text;
            text << "key " << keyHex(entry)
                << " archive " << entry.archiveIndex
                << " offset " << entry.archiveOffset
                << " size " << entry.encodedSize;
            return text.str();
        }

        bool sameEntry(
            const CascIndexEntry& left,
            const CascIndexEntry& right)
        {
            if (left.archiveIndex != right.archiveIndex)
                return false;

            if (left.archiveOffset != right.archiveOffset)
                return false;

            if (left.encodedSize != right.encodedSize)
                return false;

            return std::memcmp(
                left.key, right.key, kCascIndexKeyLength) == 0;
        }

        bool entryLess(
            const CascIndexEntry& left,
            const CascIndexEntry& right)
        {
            if (left.archiveIndex != right.archiveIndex)
                return left.archiveIndex < right.archiveIndex;

            if (left.archiveOffset != right.archiveOffset)
                return left.archiveOffset < right.archiveOffset;

            return std::memcmp(
                left.key, right.key, kCascIndexKeyLength) < 0;
        }

        // 64-bit safe seek for both POSIX and Win32 file positions.
        bool seekFile(FILE* file, uint64_t offset)
        {
#if defined(_WIN32)
            return _fseeki64(file, static_cast<__int64>(offset),
                SEEK_SET) == 0;
#else
            return fseeko(
                file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
        }

        bool readRange(
            const std::string& path,
            uint64_t offset,
            uint64_t length,
            std::vector<uint8_t>& out,
            std::string& errorOut)
        {
            FILE* file = std::fopen(path.c_str(), "rb");

            if (file == nullptr)
            {
                errorOut = path + ": cannot open for reading";
                return false;
            }

            bool ok = false;

            if (seekFile(file, offset))
            {
                out.resize(static_cast<size_t>(length));
                ok = std::fread(
                    out.data(), 1, out.size(), file) == out.size();
            }

            std::fclose(file);

            if (!ok)
            {
                errorOut = path + ": cannot read the requested range";
                out.clear();
            }

            return ok;
        }

        // Copies exactly `length` bytes from `source` at `offset` into
        // `file` at the same offset, in bounded chunks.
        // Copies |length| bytes from |sourceOffset| of |source| to
        // |outputOffset| of |file|. The legacy writer passes the same
        // value for both; repacked archives need them to differ.
        bool copyRangeAt(
            const std::string& source,
            uint64_t sourceOffset,
            uint64_t length,
            FILE* file,
            uint64_t outputOffset,
            std::string& errorOut)
        {
            FILE* input = std::fopen(source.c_str(), "rb");

            if (input == nullptr)
            {
                errorOut = source + ": cannot open for reading";
                return false;
            }

            bool ok = seekFile(input, sourceOffset);

            if (ok && !seekFile(file, outputOffset))
                ok = false;

            std::vector<uint8_t> buffer;

            while (ok && length > 0)
            {
                const size_t wanted = static_cast<size_t>(
                    length < kCascRecordChunk
                        ? length
                        : kCascRecordChunk);

                buffer.resize(wanted);

                if (std::fread(buffer.data(), 1, wanted, input) != wanted)
                {
                    errorOut = source + ": short read at the requested range";
                    ok = false;
                    break;
                }

                if (std::fwrite(buffer.data(), 1, wanted, file) != wanted)
                {
                    errorOut = "cannot write the storage archive";
                    ok = false;
                    break;
                }

                length -= wanted;
            }

            std::fclose(input);
            return ok;
        }

        bool copyRange(
            const std::string& source,
            uint64_t offset,
            uint64_t length,
            FILE* file,
            std::string& errorOut)
        {
            return copyRangeAt(
                source, offset, length, file, offset, errorOut);
        }

        bool hasBlteHeaderSpan(
            const std::string& source,
            uint64_t offset,
            uint64_t encodedSize)
        {
            if (encodedSize <= kCascBlteDelta + 3)
                return false;

            std::vector<uint8_t> magic;
            std::string ignored;

            if (!readRange(
                    source, offset + kCascBlteDelta, 4, magic, ignored))
                return false;

            return magic.size() == 4 &&
                magic[0] == 'B' && magic[1] == 'L' &&
                magic[2] == 'T' && magic[3] == 'E';
        }

        std::string jsonEscape(const std::string& text)
        {
            std::string out;
            out.reserve(text.size() + 8);

            for (size_t i = 0; i < text.size(); ++i)
            {
                const char value = text[i];

                if (value == '"' || value == '\\')
                {
                    out.push_back('\\');
                    out.push_back(value);
                }
                else if (value == '\n')
                {
                    out += "\\n";
                }
                else if (value == '\r')
                {
                    out += "\\r";
                }
                else if (value == '\t')
                {
                    out += "\\t";
                }
                else
                {
                    out.push_back(value);
                }
            }

            return out;
        }
    }


        struct LooseObjectSpec
        {
            std::string role;
            std::string ckey;
            std::string ekey;
            uint64_t decodedSize;

            LooseObjectSpec()
                : decodedSize(0)
            {
            }
        };

        bool parseDecimalU64(const std::string& text, uint64_t& valueOut)
        {
            if (text.empty())
                return false;

            char* end = nullptr;
            const unsigned long long value =
                strtoull(text.c_str(), &end, 10);

            if (end == nullptr || *end != '\0')
                return false;

            valueOut = static_cast<uint64_t>(value);
            return true;
        }

        // Reads an encoded loose CDN object from the staging tree, or
        // fetches it from the CDN when the staging copy is absent.
        bool acquireLooseObject(
            const CliOptions& options,
            const SessionResult& result,
            const std::string& ekeyHex,
            std::vector<uint8_t>& bytesOut,
            std::string& errorOut)
        {
            const std::string staged = joinPath(
                workspaceRoot(options),
                "cdn/data/" + hexPairPath(ekeyHex));

            if (readFileWhole(staged, bytesOut, errorOut))
                return true;

            if (result.cdns.hosts.empty())
            {
                errorOut =
                    "loose object " + ekeyHex +
                    " is not staged and no CDN host is known";
                return false;
            }

            const std::string relative =
                "data/" + ekeyHex.substr(0, 2) + "/" +
                ekeyHex.substr(2, 2) + "/" + ekeyHex;
            std::string lastError;

            for (size_t host = 0; host < result.cdns.hosts.size(); ++host)
            {
                const std::string url = "http://" +
                    result.cdns.hosts[host] + "/" + result.cdns.path +
                    "/" + relative;

                HttpRequestOptions httpOptions;
                httpOptions.timeoutSeconds = options.timeoutSeconds;
                httpOptions.allowInsecureTls = options.allowInsecureTls;

                HttpResult httpResult;
                std::string httpError;

                if (httpGetToBuffer(
                        url, httpOptions, httpResult, bytesOut,
                        1024ull * 1024ull * 1024ull, httpError) &&
                    !bytesOut.empty())
                    return true;

                lastError = httpError;
            }

            errorOut = "loose object " + ekeyHex +
                " could not be fetched from any CDN host: " + lastError;
            return false;
        }

        // Collects the five well-known metadata objects, resolving the
        // ROOT EKey through the encoding table (the build config lists
        // only its CKey).
        uint16_t readU16BeLocal(const uint8_t* data)
        {
            return static_cast<uint16_t>(
                (static_cast<uint16_t>(data[0]) << 8) | data[1]);
        }

        uint32_t readU32BeLocal(const uint8_t* data)
        {
            return (static_cast<uint32_t>(data[0]) << 24) |
                (static_cast<uint32_t>(data[1]) << 16) |
                (static_cast<uint32_t>(data[2]) << 8) |
                static_cast<uint32_t>(data[3]);
        }

        bool loadDecodedEncodingTable(
            const CliOptions& options,
            const SessionResult& result,
            std::vector<uint8_t>& decoded,
            std::string& errorOut)
        {
            if (result.buildConfig.encoding.empty())
            {
                errorOut = "the build config lists no encoding CKey";
                return false;
            }

            const std::string path = joinPath(
                workspaceRoot(options),
                "cdn/config/" + hexPairPath(
                    result.buildConfig.encoding));
            std::string readError;

            if (!readFileWhole(path, decoded, readError))
            {
                errorOut =
                    "the decoded encoding table is not staged (" + path +
                    ")";
                return false;
            }

            return true;
        }

        // Single streaming pass over the encoding table, returning only the
        // entries whose CKey is wanted. The table's 1.6 million entries are
        // never materialised; memory stays bounded by |wanted|.
        bool collectEncodingIdentities(
            const std::vector<uint8_t>& table,
            const std::set<std::string>& wanted,
            std::map<std::string, EncodingEntry>& out,
            std::string& errorOut)
        {
            if (table.size() < 22 || table[0] != 'E' || table[1] != 'N' ||
                table[2] != 1)
            {
                errorOut = "encoding table header is invalid";
                return false;
            }

            const uint8_t ckeySize = table[3];
            const uint8_t ekeySize = table[4];

            if (ckeySize != 16 || ekeySize != 16)
            {
                errorOut = "unsupported encoding key size";
                return false;
            }

            const uint16_t ckeyPageKB = readU16BeLocal(table.data() + 5);
            const uint32_t ckeyPageCount = readU32BeLocal(table.data() + 9);
            const uint32_t especSize = readU32BeLocal(table.data() + 18);

            if (ckeyPageKB == 0 || ckeyPageCount == 0)
            {
                errorOut = "encoding table page fields are invalid";
                return false;
            }

            const uint64_t pageBytes =
                static_cast<uint64_t>(ckeyPageKB) * 1024;
            const uint64_t indexOffset = 22u + especSize;
            const uint64_t pagesOffset =
                indexOffset + static_cast<uint64_t>(ckeyPageCount) * 32;

            if (pagesOffset + static_cast<uint64_t>(ckeyPageCount) *
                    pageBytes > table.size())
            {
                errorOut = "encoding table layout exceeds the file size";
                return false;
            }

            for (uint32_t page = 0; page < ckeyPageCount; ++page)
            {
                const uint8_t* indexEntry =
                    table.data() + indexOffset + page * 32;
                const uint8_t* pageData =
                    table.data() + pagesOffset + page * pageBytes;

                unsigned char digest[16];

                if (!computeMd5(pageData, pageBytes, digest) ||
                    std::memcmp(digest, indexEntry + 16, 16) != 0)
                {
                    errorOut = "encoding page " +
                        std::to_string(page) + " failed its hash check";
                    return false;
                }

                size_t cursor = 0;

                while (cursor < pageBytes)
                {
                    const uint8_t count = pageData[cursor];

                    if (count == 0)
                        break;

                    const size_t entrySize =
                        1 + 5 + ckeySize +
                        static_cast<size_t>(count) * ekeySize;

                    if (cursor + entrySize > pageBytes)
                        break;

                    const std::string ckey = hexEncode(
                        pageData + cursor + 6, ckeySize);

                    if (wanted.count(ckey) != 0)
                    {
                        EncodingEntry entry;
                        entry.ckey = ckey;
                        entry.decodedSize = 0;

                        for (int byte = 0; byte < 5; ++byte)
                        {
                            entry.decodedSize =
                                (entry.decodedSize << 8) |
                                pageData[cursor + 1 + byte];
                        }

                        for (uint8_t e = 0; e < count; ++e)
                        {
                            const size_t start = cursor + 6 + ckeySize +
                                static_cast<size_t>(e) * ekeySize;
                            const std::string ekey = hexEncode(
                                pageData + start, ekeySize);

                            entry.ekeys.push_back(ekey);

                            if (entry.ekey.empty())
                                entry.ekey = ekey;
                        }

                        out[ckey] = entry;
                    }

                    cursor += entrySize;
                }
            }

            return true;
        }

        bool resolveLooseObjects(
            const CliOptions& options,
            const SessionResult& result,
            std::vector<LooseObjectSpec>& specsOut,
            std::string& errorOut)
        {
            specsOut.clear();

            LooseObjectSpec encoding;
            encoding.role = "encoding";
            encoding.ckey = result.buildConfig.encoding;

            if (result.buildConfig.encodingKeys.size() > 1)
                encoding.ekey = result.buildConfig.encodingKeys[1];

            if (!result.buildConfig.encodingKeySizes.empty())
                encoding.decodedSize =
                    result.buildConfig.encodingKeySizes[0];

            LooseObjectSpec root;
            root.role = "root";
            root.ckey = result.buildConfig.root;

            if (!result.buildConfig.rootSize.empty())
                parseDecimalU64(
                    result.buildConfig.rootSize, root.decodedSize);

            LooseObjectSpec install;
            install.role = "install";

            if (!result.buildConfig.install.empty())
                install.ckey = result.buildConfig.install[0];

            if (result.buildConfig.install.size() > 1)
                install.ekey = result.buildConfig.install[1];

            if (!result.buildConfig.installSizes.empty())
                parseDecimalU64(
                    result.buildConfig.installSizes[0],
                    install.decodedSize);

            LooseObjectSpec download;
            download.role = "download";

            if (!result.buildConfig.download.empty())
                download.ckey = result.buildConfig.download[0];

            if (result.buildConfig.download.size() > 1)
                download.ekey = result.buildConfig.download[1];

            if (!result.buildConfig.downloadSizes.empty())
                parseDecimalU64(
                    result.buildConfig.downloadSizes[0],
                    download.decodedSize);

            LooseObjectSpec size;
            size.role = "size";

            if (!result.buildConfig.size.empty())
                size.ckey = result.buildConfig.size[0];

            if (result.buildConfig.size.size() > 1)
                size.ekey = result.buildConfig.size[1];

            if (!result.buildConfig.sizeSizes.empty())
                parseDecimalU64(
                    result.buildConfig.sizeSizes[0],
                    size.decodedSize);

            // The encoding table is required: it publishes ROOT's EKey
            // (the build config lists only ROOT's CKey) and it is the
            // authoritative decoded-size source for every object except
            // the table itself.
            std::vector<uint8_t> decodedEncoding;
            std::string readError;
            const std::string encodingPath = joinPath(
                workspaceRoot(options),
                "cdn/config/" + hexPairPath(encoding.ckey));

            if (!readFileWhole(
                    encodingPath, decodedEncoding, readError))
            {
                errorOut =
                    "cannot resolve well-known metadata: the decoded "
                    "encoding table is not staged (" + encodingPath +
                    ")";
                return false;
            }

            EncodingTable table;
            std::string parseError;

            if (!table.parse(decodedEncoding, parseError))
            {
                errorOut =
                    "cannot parse the encoding table: " + parseError;
                return false;
            }

            if (root.ekey.empty())
            {
                EncodingEntry entry;

                if (!table.lookup(root.ckey, entry) ||
                    entry.ekeys.empty())
                {
                    errorOut =
                        "ROOT CKey " + root.ckey +
                        " is absent from the encoding table";
                    return false;
                }

                root.ekey = entry.ekeys[0];
            }

            std::vector<LooseObjectSpec> resolved;
            resolved.push_back(encoding);
            resolved.push_back(root);
            resolved.push_back(download);
            resolved.push_back(install);
            resolved.push_back(size);

            for (size_t i = 0; i < resolved.size(); ++i)
            {
                if (resolved[i].role == "encoding")
                {
                    specsOut.push_back(resolved[i]);
                    continue;
                }

                EncodingEntry entry;

                if (table.lookup(resolved[i].ckey, entry) &&
                    entry.decodedSize > 0)
                {
                    resolved[i].decodedSize = entry.decodedSize;
                }

                specsOut.push_back(resolved[i]);
            }


            for (size_t i = 0; i < specsOut.size(); ++i)
            {
                if (specsOut[i].ckey.size() != 32 ||
                    specsOut[i].ekey.size() != 32)
                {
                    errorOut = "loose metadata object '" +
                        specsOut[i].role +
                        "' has no usable CKey/EKey in the build config";
                    return false;
                }
            }

            return true;
        }

        bool verifyLooseObjectBytes(
            const LooseObjectSpec& spec,
            const std::vector<uint8_t>& encoded,
            std::vector<uint8_t>& decodedOut,
            std::string& errorOut)
        {
            if (encoded.size() < 8 ||
                encoded[0] != 'B' || encoded[1] != 'L' ||
                encoded[2] != 'T' || encoded[3] != 'E')
            {
                errorOut = spec.role + ": loose object is not BLTE";
                return false;
            }

            long long expected =
                spec.decodedSize > 0
                    ? static_cast<long long>(spec.decodedSize)
                    : -1;

            if (!decodeBlteBuffer(encoded, expected, decodedOut, errorOut))
            {
                errorOut = spec.role + ": BLTE decode failed: " + errorOut;
                return false;
            }

            std::string digest;

            if (!computeMd5Hex(decodedOut, digest) ||
                digest != spec.ckey)
            {
                errorOut = spec.role +
                    ": decoded MD5 does not match the expected CKey";
                return false;
            }

            if (spec.decodedSize > 0 &&
                decodedOut.size() != spec.decodedSize)
            {
                errorOut = spec.role +
                    ": decoded size does not match the build config";
                return false;
            }

            return true;
        }

    std::string cascIndexFileName(uint8_t bucket, uint32_t version)
    {
        static const char digits[] = "0123456789abcdef";

        std::string name;
        name.push_back(digits[(bucket >> 4) & 0x0F]);
        name.push_back(digits[bucket & 0x0F]);

        char versionText[16];
        std::snprintf(
            versionText, sizeof(versionText), "%08x", version);
        name += versionText;
        name += ".idx";
        return name;
    }

    std::vector<uint8_t> buildSyntheticRecordHeader(
        const std::string& ekeyHex,
        uint32_t encodedSize)
    {
        std::vector<uint8_t> ekeyBytes;

        if (!decodeHex(ekeyHex, ekeyBytes) || ekeyBytes.size() != 16)
            return std::vector<uint8_t>();

        std::vector<uint8_t> header;
        for (size_t i = 0; i < ekeyBytes.size(); ++i)
            header.push_back(ekeyBytes[ekeyBytes.size() - 1 - i]);

        putU32LE(header, encodedSize);
        header.push_back(0x00);
        header.push_back(0x00);
        putU32LE(
            header,
            jenkins::hashlittle(
                header.data(), header.size(), kCascJenkinsInitval));
        putU32LE(header, 0);

        return header;
    }

    std::vector<uint8_t> buildCascIndexFile(
        uint8_t bucket,
        const std::vector<CascIndexEntry>& entries)
    {
        std::vector<uint8_t> header;
        header.push_back(0x07);
        header.push_back(0x00);
        header.push_back(bucket);
        header.push_back(0x00);
        header.push_back(0x04);
        header.push_back(0x05);
        header.push_back(0x09);
        header.push_back(kCascFileOffsetBits);
        putU64LE(header, kCascSegmentSize);

        std::vector<uint8_t> file;
        file.reserve(
            kCascHeaderAreaLength + 8 + entries.size() * 18);

        putU32LE(file, kCascHeaderBlockSize);
        putU32LE(file, jenkins::hashlittle(header.data(), header.size()));
        file.insert(file.end(), header.begin(), header.end());

        for (size_t i = 0; i < kCascHeaderPadding; ++i)
            file.push_back(0);

        if (entries.empty())
        {
            file.resize(kCascEmptyBucketSize, 0);
            return file;
        }

        const uint32_t blockSize = static_cast<uint32_t>(
            entries.size() * kCascIndexEntryLength);
        uint32_t hashLow = 0;
        uint32_t hashHigh = 0;

        std::vector<uint8_t> block;
        block.reserve(blockSize);

        for (size_t i = 0; i < entries.size(); ++i)
        {
            const CascIndexEntry& entry = entries[i];
            block.insert(
                block.end(),
                entry.key,
                entry.key + kCascIndexKeyLength);
            putU40BE(block, storageOffsetOf(entry));
            putU32LE(block, entry.encodedSize);

            jenkins::hashlittle2(
                block.data() + block.size() - kCascIndexEntryLength,
                kCascIndexEntryLength,
                &hashHigh,
                &hashLow);
        }

        putU32LE(file, blockSize);
        putU32LE(file, hashHigh);
        file.insert(file.end(), block.begin(), block.end());
        return file;
    }

    bool parseCascIndexFile(
        const std::vector<uint8_t>& data,
        uint8_t expectedBucket,
        std::vector<CascIndexEntry>& entriesOut,
        std::string& errorOut)
    {
        entriesOut.clear();

        if (data.size() < kCascHeaderAreaLength)
        {
            errorOut = "index file is shorter than the header area";
            return false;
        }

        const uint32_t headerBlockSize =
            static_cast<uint32_t>(data[0]) |
            (static_cast<uint32_t>(data[1]) << 8) |
            (static_cast<uint32_t>(data[2]) << 16) |
            (static_cast<uint32_t>(data[3]) << 24);
        const uint32_t headerBlockHash =
            static_cast<uint32_t>(data[4]) |
            (static_cast<uint32_t>(data[5]) << 8) |
            (static_cast<uint32_t>(data[6]) << 16) |
            (static_cast<uint32_t>(data[7]) << 24);

        if (headerBlockSize != kCascHeaderBlockSize)
        {
            errorOut = "unexpected header block size";
            return false;
        }

        if (jenkins::hashlittle(data.data() + 8, headerBlockSize) !=
            headerBlockHash)
        {
            errorOut = "header guard hash mismatch";
            return false;
        }

        const uint8_t* header = data.data() + 8;

        if (header[0] != 0x07 || header[1] != 0x00)
        {
            errorOut = "unexpected index version";
            return false;
        }

        if (header[2] != expectedBucket)
        {
            errorOut = "bucket byte does not match the file name";
            return false;
        }

        if (header[3] != 0x00 || header[4] != 0x04 ||
            header[5] != 0x05 || header[6] != 0x09 ||
            header[7] != kCascFileOffsetBits)
        {
            errorOut = "unexpected index field lengths";
            return false;
        }

        for (size_t i = 0; i < kCascHeaderPadding; ++i)
        {
            if (data[24 + i] != 0)
            {
                errorOut = "header padding is not zero";
                return false;
            }
        }

        const size_t blockStart = kCascHeaderAreaLength;

        if (data.size() == blockStart)
        {
            return true;
        }

        if (data.size() < blockStart + 8)
        {
            errorOut = "entry block guard is truncated";
            return false;
        }

        const uint32_t blockSize =
            static_cast<uint32_t>(data[blockStart]) |
            (static_cast<uint32_t>(data[blockStart + 1]) << 8) |
            (static_cast<uint32_t>(data[blockStart + 2]) << 16) |
            (static_cast<uint32_t>(data[blockStart + 3]) << 24);
        const uint32_t blockHash =
            static_cast<uint32_t>(data[blockStart + 4]) |
            (static_cast<uint32_t>(data[blockStart + 5]) << 8) |
            (static_cast<uint32_t>(data[blockStart + 6]) << 16) |
            (static_cast<uint32_t>(data[blockStart + 7]) << 24);

        if (blockSize == 0)
            return true;

        if (blockSize % kCascIndexEntryLength != 0)
        {
            errorOut = "entry block size is not a multiple of 18";
            return false;
        }

        if (blockStart + 8 + blockSize > data.size())
        {
            errorOut = "entry block is truncated";
            return false;
        }

        uint32_t hashLow = 0;
        uint32_t hashHigh = 0;
        const uint8_t* block = data.data() + blockStart + 8;

        for (size_t i = 0; i < blockSize / kCascIndexEntryLength; ++i)
        {
            jenkins::hashlittle2(
                block + i * kCascIndexEntryLength,
                kCascIndexEntryLength,
                &hashHigh,
                &hashLow);
        }

        if (hashHigh != blockHash)
        {
            errorOut = "entry guard hash mismatch";
            return false;
        }

        for (size_t i = 0; i < blockSize / kCascIndexEntryLength; ++i)
        {
            const uint8_t* raw = block + i * kCascIndexEntryLength;
            CascIndexEntry entry;

            std::memcpy(entry.key, raw, kCascIndexKeyLength);

            uint64_t storageOffset = 0;

            for (size_t b = 0; b < 5; ++b)
            {
                storageOffset = (storageOffset << 8) |
                    static_cast<uint64_t>(raw[9 + b]);
            }

            entry.archiveIndex = static_cast<uint32_t>(
                storageOffset >> kCascFileOffsetBits);
            entry.archiveOffset = static_cast<uint32_t>(
                storageOffset & ((static_cast<uint64_t>(1) <<
                    kCascFileOffsetBits) - 1));
            entry.encodedSize =
                static_cast<uint32_t>(raw[14]) |
                (static_cast<uint32_t>(raw[15]) << 8) |
                (static_cast<uint32_t>(raw[16]) << 16) |
                (static_cast<uint32_t>(raw[17]) << 24);

            if (entry.archiveIndex >= 1024)
            {
                errorOut = "index entry archive index is out of range";
                entriesOut.clear();
                return false;
            }

            entriesOut.push_back(entry);
        }

        return true;
    }

    bool planCascStorageRecords(
        const std::vector<CascStorageRecord>& input,
        std::vector<CascIndexEntry>& planOut,
        size_t& exactDuplicatesOut,
        std::string& errorOut)
    {
        planOut.clear();
        exactDuplicatesOut = 0;

        for (size_t i = 0; i < input.size(); ++i)
        {
            planOut.push_back(input[i].entry);
        }

        std::sort(planOut.begin(), planOut.end(), entryLess);

        std::vector<CascIndexEntry> unique;

        for (size_t i = 0; i < planOut.size(); ++i)
        {
            if (!unique.empty() && sameEntry(unique.back(), planOut[i]))
            {
                ++exactDuplicatesOut;
                continue;
            }

            unique.push_back(planOut[i]);
        }

        for (size_t i = 1; i < unique.size(); ++i)
        {
            if (keyString(unique[i - 1]) != keyString(unique[i]))
                continue;

            std::ostringstream message;
            message << "EKey-prefix collision: "
                << describeEntry(unique[i - 1]) << " and "
                << describeEntry(unique[i])
                << " share the nine-byte prefix "
                << keyHex(unique[i]);
            errorOut = message.str();
            planOut.clear();
            return false;
        }

        planOut.swap(unique);
        return true;
    }

    bool materializeCascStorage(
        const CliOptions& options,
        const SessionResult& result,
        CascStorageResult& out,
        std::string& errorOut)
    {
        out = CascStorageResult();

        if (options.cascStorageDirectory.empty())
            return true;

        out.enabled = true;
        out.rootDirectory = options.cascStorageDirectory;

        if (!result.metadataChainResolved || !result.cdnConfig.valid)
        {
            out.state = "failed";
            errorOut =
                "CASC storage requires a resolved CDN configuration";
            return false;
        }

        if (result.cdnConfig.archives.empty() &&
            !options.cascSyntheticMetadata)
        {
            out.state = "failed";
            errorOut = "CDN configuration lists no data archives";
            return false;
        }

        if (options.cascStorageDirectory.size() == 0)
        {
            out.state = "failed";
            errorOut = "CASC storage directory must not be empty";
            return false;
        }

        std::vector<CascStorageRecord> candidates;

        for (size_t archiveIndex = 0;
             archiveIndex < result.cdnConfig.archives.size();
             ++archiveIndex)
        {
            const std::string& hash =
                result.cdnConfig.archives[archiveIndex];
            const std::string indexRelative =
                "cdn/data/" + hexPairPath(hash) + ".index";
            const std::string payloadRelative =
                "cdn/data/" + hexPairPath(hash);
            const std::string indexPath = joinPath(
                workspaceRoot(options), indexRelative);
            const std::string payloadPath = joinPath(
                workspaceRoot(options), payloadRelative);

            if (archiveIndex >= 1024)
            {
                out.state = "failed";
                errorOut =
                    "archive index exceeds the 30-bit offset field";
                return false;
            }

            std::vector<uint8_t> indexBytes;

            if (!readFileWhole(indexPath, indexBytes, errorOut))
            {
                std::ostringstream message;
                message << "data archive " << archiveIndex
                    << ": index was not acquired (" << indexRelative
                    << ")";
                out.warnings.push_back(message.str());
                continue;
            }

            ArchiveIndexInfo info;
            std::string indexError;

            if (!parseAndVerifyArchiveIndex(
                    indexBytes, hash, info, indexError))
            {
                std::ostringstream message;
                message << "data archive " << archiveIndex
                    << ": index failed verification: " << indexError;
                out.warnings.push_back(message.str());
                continue;
            }

            const long long payloadSize = fileSize(payloadPath);

            if (payloadSize < 0)
            {
                std::ostringstream message;
                message << "data archive " << archiveIndex
                    << ": payload was not acquired (" << payloadRelative
                    << ")";
                out.warnings.push_back(message.str());
                continue;
            }

            for (size_t entryIndex = 0;
                 entryIndex < info.entries.size();
                 ++entryIndex)
            {
                const ArchiveIndexEntry& source =
                    info.entries[entryIndex];

                ++out.recordsConsidered;

                if (source.key.size() < kCascIndexKeyLength)
                {
                    ++out.recordsSkippedUnusable;
                    continue;
                }

                if (source.archiveOffset >=
                        (static_cast<uint64_t>(1) << kCascFileOffsetBits) ||
                    source.encodedSize == 0 ||
                    source.encodedSize > 0xFFFFFFFFULL)
                {
                    ++out.recordsSkippedUnusable;
                    continue;
                }

                const uint64_t end =
                    source.archiveOffset + source.encodedSize;

                if (end > static_cast<uint64_t>(payloadSize))
                {
                    ++out.recordsSkippedUnusable;
                    continue;
                }

                const bool hasSpan = hasBlteHeaderSpan(
                    payloadPath,
                    source.archiveOffset,
                    source.encodedSize);

                if (!hasSpan && !options.cascReconstructArchiveHeaders)
                {
                    ++out.recordsSkippedUnusable;
                    continue;
                }

                CascStorageRecord record;
                std::memcpy(
                    record.entry.key, source.key.data(),
                    kCascIndexKeyLength);
                record.entry.archiveIndex =
                    static_cast<uint32_t>(archiveIndex);
                record.entry.archiveOffset =
                    static_cast<uint32_t>(source.archiveOffset);
                record.entry.encodedSize =
                    static_cast<uint32_t>(source.encodedSize);
                record.sourceOffset =
                    static_cast<uint32_t>(source.archiveOffset);
                record.sourceSize =
                    static_cast<uint32_t>(source.encodedSize);
                record.archiveHash = hash;
                record.sourcePath = payloadPath;

                if (!hasSpan)
                {
                    // Raw CDN representation: the payload begins with BLTE
                    // and carries no local header span. Only a full 16-byte
                    // EKey can be reconstructed into a local header.
                    std::vector<uint8_t> magic;
                    std::string magicError;

                    if (!readRange(
                            payloadPath, source.archiveOffset, 4, magic,
                            magicError) ||
                        magic.size() != 4 || magic[0] != 'B' ||
                        magic[1] != 'L' || magic[2] != 'T' ||
                        magic[3] != 'E')
                    {
                        ++out.recordsSkippedUnusable;
                        continue;
                    }

                    record.reconstructed = true;
                    record.ekeyHex = source.key.size() == 16
                        ? hexEncode(source.key.data(), 16)
                        : std::string();
                }

                candidates.push_back(record);
            }
        }

        // Every record that needs a rebuilt header must first prove its
        // identity: the payload decodes, its decoded MD5 is a CKey in the
        // encoding table, the table lists this archive EKey for that CKey,
        // and the decoded size agrees.
        if (options.cascReconstructArchiveHeaders)
        {
            std::map<size_t, std::string> ckeyByIndex;
            std::map<size_t, uint64_t> decodedSizeByIndex;
            std::set<std::string> wanted;

            for (size_t i = 0; i < candidates.size(); ++i)
            {
                if (!candidates[i].reconstructed)
                    continue;

                if (candidates[i].ekeyHex.size() != 32)
                {
                    ++out.recordsRejectedIdentity;

                    if (out.rejectedRecordSamples.size() < 64)
                    {
                        out.rejectedRecordSamples.push_back(
                            hexEncode(
                                candidates[i].entry.key,
                                kCascIndexKeyLength) +
                            ": index key is shorter than 16 bytes");
                    }

                    continue;
                }

                std::vector<uint8_t> encoded;
                std::string readError;

                if (!readRange(
                        candidates[i].sourcePath,
                        candidates[i].sourceOffset,
                        candidates[i].sourceSize, encoded, readError))
                {
                    ++out.recordsRejectedIdentity;

                    if (out.rejectedRecordSamples.size() < 64)
                    {
                        out.rejectedRecordSamples.push_back(
                            candidates[i].ekeyHex +
                            ": payload cannot be read: " + readError);
                    }

                    continue;
                }

                std::vector<uint8_t> decoded;
                std::string decodeError;

                if (!decodeBlteBuffer(
                        encoded, -1, decoded, decodeError))
                {
                    ++out.recordsRejectedIdentity;

                    if (out.rejectedRecordSamples.size() < 64)
                    {
                        out.rejectedRecordSamples.push_back(
                            candidates[i].ekeyHex +
                            ": BLTE does not decode: " + decodeError);
                    }

                    continue;
                }

                std::string ckeyHex;

                if (!computeMd5Hex(decoded, ckeyHex))
                {
                    out.state = "failed";
                    errorOut = "cannot hash a decoded archive record";
                    return false;
                }

                wanted.insert(ckeyHex);
                ckeyByIndex[i] = ckeyHex;
                decodedSizeByIndex[i] = decoded.size();
            }

            std::map<std::string, EncodingEntry> identities;

            if (!wanted.empty())
            {
                std::vector<uint8_t> table;
                std::string tableError;

                if (!loadDecodedEncodingTable(
                        options, result, table, tableError) ||
                    !collectEncodingIdentities(
                        table, wanted, identities, tableError))
                {
                    out.state = "failed";
                    errorOut =
                        "cannot verify reconstructed records: " +
                        tableError;
                    return false;
                }
            }

            std::vector<CascStorageRecord> kept;
            kept.reserve(candidates.size());

            for (size_t i = 0; i < candidates.size(); ++i)
            {
                if (!candidates[i].reconstructed)
                {
                    kept.push_back(candidates[i]);
                    continue;
                }

                const std::map<size_t, std::string>::const_iterator ckey =
                    ckeyByIndex.find(i);

                if (ckey == ckeyByIndex.end())
                    continue;

                const std::map<std::string, EncodingEntry>::const_iterator
                    identity = identities.find(ckey->second);

                if (identity == identities.end())
                {
                    ++out.recordsRejectedIdentity;

                    if (out.rejectedRecordSamples.size() < 64)
                    {
                        out.rejectedRecordSamples.push_back(
                            candidates[i].ekeyHex +
                            ": decoded CKey is absent from the encoding "
                            "table");
                    }

                    continue;
                }

                bool ekeyListed = false;

                for (size_t e = 0;
                     e < identity->second.ekeys.size(); ++e)
                {
                    if (identity->second.ekeys[e] ==
                        candidates[i].ekeyHex)
                    {
                        ekeyListed = true;
                        break;
                    }
                }

                if (!ekeyListed)
                {
                    ++out.recordsRejectedIdentity;

                    if (out.rejectedRecordSamples.size() < 64)
                    {
                        out.rejectedRecordSamples.push_back(
                            candidates[i].ekeyHex +
                            ": encoding table lists a different EKey for "
                            "this CKey");
                    }

                    continue;
                }

                if (identity->second.decodedSize !=
                    decodedSizeByIndex[i])
                {
                    ++out.recordsRejectedIdentity;

                    if (out.rejectedRecordSamples.size() < 64)
                    {
                        out.rejectedRecordSamples.push_back(
                            candidates[i].ekeyHex +
                            ": decoded size differs from the encoding "
                            "table");
                    }

                    continue;
                }

                CascStorageRecord record = candidates[i];
                record.decodedSize = decodedSizeByIndex[i];
                record.ckeyHex = ckey->second;
                record.entry.encodedSize =
                    static_cast<uint32_t>(30 + record.sourceSize);
                kept.push_back(record);
                ++out.recordsReconstructed;
            }

            candidates.swap(kept);
        }

        // Opt-in: synthesize local records for the well-known metadata
        // objects, which exist only as loose CDN objects on this CDN.
        std::vector<CascStorageRecord> syntheticRecords;

        if (options.cascSyntheticMetadata)
        {
            std::vector<LooseObjectSpec> specs;

            if (!resolveLooseObjects(options, result, specs, errorOut))
            {
                out.state = "failed";
                return false;
            }

            uint64_t nextOffset = 0;

            for (size_t i = 0; i < candidates.size(); ++i)
            {
                if (candidates[i].entry.archiveIndex != 0)
                    continue;

                const uint64_t end =
                    static_cast<uint64_t>(
                        candidates[i].entry.archiveOffset) +
                    candidates[i].entry.encodedSize;

                if (end > nextOffset)
                    nextOffset = end;
            }

            nextOffset = (nextOffset + 15) &
                ~static_cast<uint64_t>(15);

            for (size_t i = 0; i < specs.size(); ++i)
            {
                std::vector<uint8_t> keyBytes;

                if (!decodeHex(specs[i].ekey, keyBytes) ||
                    keyBytes.size() != 16)
                {
                    out.state = "failed";
                    errorOut = specs[i].role +
                        ": EKey is not valid hex";
                    return false;
                }

                bool alreadyPresent = false;

                for (size_t c = 0; c < candidates.size(); ++c)
                {
                    if (std::memcmp(
                            candidates[c].entry.key,
                            keyBytes.data(),
                            kCascIndexKeyLength) == 0)
                    {
                        alreadyPresent = true;
                        break;
                    }
                }

                if (alreadyPresent)
                {
                    out.warnings.push_back(
                        specs[i].role + ": a verified archive record "
                        "already owns this EKey prefix; the record is "
                        "not replaced by a synthetic one");
                    ++out.syntheticSkippedExisting;
                    continue;
                }

                std::vector<uint8_t> encoded;
                std::string looseError;

                if (!acquireLooseObject(
                        options, result, specs[i].ekey, encoded,
                        looseError))
                {
                    out.state = "failed";
                    errorOut = looseError;
                    return false;
                }

                std::vector<uint8_t> decoded;

                if (!verifyLooseObjectBytes(
                        specs[i], encoded, decoded, looseError))
                {
                    out.state = "failed";
                    errorOut = looseError;
                    return false;
                }

                const uint64_t recordSize = 30 + encoded.size();

                if (recordSize > 0xFFFFFFFFULL ||
                    nextOffset + recordSize >=
                        (static_cast<uint64_t>(1) <<
                            kCascFileOffsetBits))
                {
                    out.state = "failed";
                    errorOut = specs[i].role +
                        ": synthetic record exceeds the 30-bit "
                        "archive extent";
                    return false;
                }

                const std::vector<uint8_t> header =
                    buildSyntheticRecordHeader(
                        specs[i].ekey,
                        static_cast<uint32_t>(recordSize));

                if (header.size() != 30)
                {
                    out.state = "failed";
                    errorOut = specs[i].role +
                        ": synthetic header construction failed";
                    return false;
                }

                CascStorageRecord record;
                std::memcpy(
                    record.entry.key, keyBytes.data(),
                    kCascIndexKeyLength);
                record.entry.archiveIndex = 0;
                record.entry.archiveOffset =
                    static_cast<uint32_t>(nextOffset);
                record.entry.encodedSize =
                    static_cast<uint32_t>(recordSize);
                record.archiveHash = "synthetic";
                record.synthetic = true;
                record.blob = header;
                record.blob.insert(
                    record.blob.end(),
                    encoded.begin(), encoded.end());

                CascSyntheticRecordInfo info;
                info.role = specs[i].role;
                info.ckey = specs[i].ckey;
                info.ekey = specs[i].ekey;
                info.decodedSize = decoded.size();
                info.cdnEncodedSize = encoded.size();
                info.localRecordSize = recordSize;
                info.archiveIndex = 0;
                info.archiveOffset = nextOffset;
                info.field14 = 0;
                info.field15 = 0;
                info.jenkinsOk = true;
                info.checksumHex = "00000000";
                info.checksumStatus =
                    "unavailable: original CDN archive offset is "
                    "unknown; checksum zeroed";
                info.verification =
                    "decoded MD5 equals CKey; decoded size equals the "
                    "encoding-table size";
                info.reason =
                    "loose CDN object; absent from all acquired "
                    "archive indexes";
                out.syntheticRecords.push_back(info);

                syntheticRecords.push_back(record);
                nextOffset += recordSize;
            }
        }

        std::vector<CascStorageRecord> allRecords = candidates;
        allRecords.insert(
            allRecords.end(),
            syntheticRecords.begin(), syntheticRecords.end());

        out.recordsPlanned = allRecords.size();

        std::vector<CascIndexEntry> plan;
        std::string planError;

        if (!planCascStorageRecords(
                allRecords, plan, out.exactDuplicates, planError))
        {
            out.state = "failed";
            errorOut = planError;
            return false;
        }

        if (plan.empty())
        {
            out.state = "failed";
            errorOut =
                "no usable archive records were acquired and no "
                "synthetic records were requested; refusing to write "
                "an empty storage";
            return false;
        }

        out.recordsPlanned = plan.size();

        // Preflight passed; only now create the output tree.
        if (!makeDirectoriesRecursive(
                joinPath(options.cascStorageDirectory, "Data/data"),
                errorOut) ||
            !makeDirectoriesRecursive(
                joinPath(options.cascStorageDirectory, "Data/config"),
                errorOut))
        {
            out.state = "failed";
            return false;
        }

        // Collapse exact duplicates, then copy the exact record bytes
        // into sparse data archives at their original offsets.
        std::vector<const CascStorageRecord*> ordered;

        for (size_t i = 0; i < candidates.size(); ++i)
        {
            ordered.push_back(&candidates[i]);
        }

        std::sort(
            ordered.begin(), ordered.end(),
            [](const CascStorageRecord* left,
               const CascStorageRecord* right)
            {
                return entryLess(left->entry, right->entry);
            });

        std::vector<CascIndexEntry> writtenEntries;

        size_t position = 0;

        while (position < ordered.size())
        {
            const uint32_t archiveIndex =
                ordered[position]->entry.archiveIndex;
            std::ostringstream name;
            name << "data.";
            name.width(3);
            name.fill('0');
            name << archiveIndex;
            const std::string archivePath = joinPath(
                joinPath(options.cascStorageDirectory, "Data/data"),
                name.str());

            std::FILE* file = std::fopen(archivePath.c_str(), "wb");

            if (file == nullptr)
            {
                out.state = "failed";
                errorOut = archivePath + ": cannot create";
                return false;
            }

            size_t localIndex = position;
            bool repack = false;

            for (size_t probe = position;
                 probe < ordered.size() &&
                 ordered[probe]->entry.archiveIndex == archiveIndex;
                 ++probe)
            {
                if (ordered[probe]->reconstructed)
                {
                    repack = true;
                    break;
                }
            }

            uint64_t cursor = 0;

            while (localIndex < ordered.size() &&
                   ordered[localIndex]->entry.archiveIndex == archiveIndex)
            {
                const CascStorageRecord& record = *ordered[localIndex];
                std::string copyError;

                if (!writtenEntries.empty() &&
                    sameEntry(writtenEntries.back(), record.entry))
                {
                    ++localIndex;
                    continue;
                }

                if (!repack)
                {
                    if (!copyRange(
                            record.sourcePath,
                            record.sourceOffset,
                            record.sourceSize,
                            file,
                            copyError))
                    {
                        std::fclose(file);
                        out.state = "failed";
                        errorOut = copyError;
                        return false;
                    }

                    writtenEntries.push_back(record.entry);
                    out.recordBytes += record.entry.encodedSize;
                    ++localIndex;
                    continue;
                }

                // Repacked archive: records are placed at deterministic
                // 16-byte aligned offsets in plan order.
                CascIndexEntry entry = record.entry;
                const uint64_t offset =
                    (cursor + 15) & ~static_cast<uint64_t>(15);

                if (offset + record.entry.encodedSize >=
                    (static_cast<uint64_t>(1) << kCascFileOffsetBits))
                {
                    std::fclose(file);
                    out.state = "failed";
                    errorOut = "repacked archive exceeds the 30-bit offset "
                        "field";
                    return false;
                }

                entry.archiveOffset = static_cast<uint32_t>(offset);

                if (!seekFile(file, offset))
                {
                    std::fclose(file);
                    out.state = "failed";
                    errorOut = "cannot seek in " + archivePath;
                    return false;
                }

                if (record.reconstructed)
                {
                    const std::vector<uint8_t> header =
                        buildSyntheticRecordHeader(
                            record.ekeyHex, entry.encodedSize);

                    if (header.size() != 30 ||
                        std::fwrite(
                            header.data(), 1, header.size(), file) !=
                            header.size())
                    {
                        std::fclose(file);
                        out.state = "failed";
                        errorOut =
                            "cannot write a reconstructed header for " +
                            record.ekeyHex;
                        return false;
                    }

                    if (!copyRangeAt(
                            record.sourcePath,
                            record.sourceOffset,
                            record.sourceSize,
                            file,
                            offset + 30,
                            copyError))
                    {
                        std::fclose(file);
                        out.state = "failed";
                        errorOut = copyError;
                        return false;
                    }

                    CascReconstructedRecordInfo info;
                    info.ekey = record.ekeyHex;
                    info.ckey = record.ckeyHex;
                    info.decodedSize = record.decodedSize;
                    info.cdnEncodedSize = record.sourceSize;
                    info.localRecordSize = entry.encodedSize;
                    info.archiveIndex = archiveIndex;
                    info.archiveOffset = offset;
                    info.sourceOffset = record.sourceOffset;
                    info.verification =
                        "payload bytes preserved; decoded MD5 equals a "
                        "CKey in the encoding table and the table lists "
                        "this EKey with the same decoded size";
                    info.checksumStatus =
                        "zero: the offset-bound checksum transform could "
                        "not be recovered from offset and payload";
                    out.reconstructedRecords.push_back(info);
                }
                else if (!copyRangeAt(
                             record.sourcePath,
                             record.sourceOffset,
                             record.sourceSize,
                             file,
                             offset,
                             copyError))
                {
                    std::fclose(file);
                    out.state = "failed";
                    errorOut = copyError;
                    return false;
                }

                writtenEntries.push_back(entry);
                out.recordBytes += entry.encodedSize;
                cursor = offset + entry.encodedSize;
                ++localIndex;
            }

            if (repack && !seekFile(file, cursor))
            {
                std::fclose(file);
                out.state = "failed";
                errorOut = "cannot size " + archivePath;
                return false;
            }

            std::fclose(file);
            ++out.archivesWritten;
            position = localIndex;
        }

        if (!syntheticRecords.empty())
        {
            const std::string archivePath = joinPath(
                joinPath(options.cascStorageDirectory, "Data/data"),
                "data.000");

            std::FILE* file = std::fopen(
                archivePath.c_str(), "r+b");

            if (file == nullptr)
                file = std::fopen(archivePath.c_str(), "wb");

            if (file == nullptr)
            {
                out.state = "failed";
                errorOut = archivePath + ": cannot create";
                return false;
            }

            for (size_t i = 0; i < syntheticRecords.size(); ++i)
            {
                const CascStorageRecord& record =
                    syntheticRecords[i];

                if (!seekFile(file, record.entry.archiveOffset) ||
                    std::fwrite(
                        record.blob.data(), 1, record.blob.size(),
                        file) != record.blob.size())
                {
                    std::fclose(file);
                    out.state = "failed";
                    errorOut =
                        "cannot write a synthetic record into " +
                        archivePath;
                    return false;
                }

                writtenEntries.push_back(record.entry);
                out.recordBytes += record.entry.encodedSize;
            }

            std::fclose(file);

            if (out.archivesWritten == 0)
                ++out.archivesWritten;

            out.syntheticWritten = syntheticRecords.size();
        }

        out.recordsWritten = writtenEntries.size();

        // Bucket the written entries and emit all 16 index files.
        std::vector<std::vector<CascIndexEntry> > buckets(kCascBucketCount);

        for (size_t i = 0; i < writtenEntries.size(); ++i)
        {
            const uint8_t bucket =
                static_cast<uint8_t>(writtenEntries[i].key[0] >> 4);
            buckets[bucket].push_back(writtenEntries[i]);
        }

        for (size_t bucket = 0; bucket < kCascBucketCount; ++bucket)
        {
            std::sort(
                buckets[bucket].begin(), buckets[bucket].end(),
                entryLess);

            const std::vector<uint8_t> bytes = buildCascIndexFile(
                static_cast<uint8_t>(bucket), buckets[bucket]);
            const std::string indexPath = joinPath(
                joinPath(options.cascStorageDirectory, "Data/data"),
                cascIndexFileName(
                    static_cast<uint8_t>(bucket), kCascIndexVersion));

            if (!writeFileWhole(indexPath, bytes, errorOut))
            {
                out.state = "failed";
                return false;
            }

            std::vector<CascIndexEntry> checked;
            std::string verifyError;

            if (!parseCascIndexFile(
                    bytes, static_cast<uint8_t>(bucket), checked,
                    verifyError) ||
                checked.size() != buckets[bucket].size())
            {
                out.state = "failed";
                errorOut = std::string("index self-check failed for ") +
                    cascIndexFileName(
                        static_cast<uint8_t>(bucket),
                        kCascIndexVersion) + ": " + verifyError;
                return false;
            }

            ++out.indexFilesWritten;
            out.indexBytes += bytes.size();

            if (buckets[bucket].empty())
                ++out.emptyBuckets;
            else
                ++out.populatedBuckets;
        }

        // Write .build.info and copy decoded metadata from the staging
        // tree, mirroring the install layout mapping.
        const std::string buildInfoText =
            renderBuildInfoText(result);
        std::vector<uint8_t> buildInfoBytes(
            buildInfoText.begin(), buildInfoText.end());

        if (!writeFileWhole(
                joinPath(options.cascStorageDirectory, ".build.info"),
                buildInfoBytes, errorOut))
        {
            out.state = "failed";
            return false;
        }

        // Completeness is asserted on the EKey prefixes stored in the
        // index; the build config lists CKes for encoding and root.
        std::vector<std::string> metadataPrefixes;
        std::vector<LooseObjectSpec> wellKnown;

        if (result.buildConfig.encoding.empty())
        {
            out.warnings.push_back(
                "metadata completeness not asserted: the build config "
                "lists no encoding CKey");
        }
        else if (resolveLooseObjects(options, result, wellKnown, errorOut))
        {
            metadataPrefixes.push_back(wellKnown[0].ekey);
            metadataPrefixes.push_back(wellKnown[1].ekey);
        }
        else
        {
            out.warnings.push_back(
                "metadata completeness not asserted: " + errorOut);
            errorOut.clear();

            if (!result.buildConfig.encoding.empty())
                metadataPrefixes.push_back(
                    result.buildConfig.encoding);
            if (!result.buildConfig.root.empty())
                metadataPrefixes.push_back(result.buildConfig.root);
        }

        for (size_t i = 0; i < result.files.size(); ++i)
        {
            const ManifestFileEntry& file = result.files[i];

            if (file.status != FileStatus::Downloaded &&
                file.status != FileStatus::SkippedExisting)
                continue;

            const bool metadataObject =
                startsWith(file.logicalName, "root") ||
                startsWith(file.logicalName, "encoding") ||
                startsWith(file.logicalName, "install") ||
                startsWith(file.logicalName, "download") ||
                startsWith(file.logicalName, "size");
            const bool configFile =
                file.logicalName == "build-config" ||
                file.logicalName == "cdn-config";

            if (!metadataObject && !configFile)
                continue;

            if (!startsWith(file.relativeOutputPath, "cdn/config/"))
                continue;

            const std::string source = joinPath(
                workspaceRoot(options), file.relativeOutputPath);
            const std::string targetRelative =
                "Data/config/" + file.relativeOutputPath.substr(11);
            const std::string target = joinPath(
                options.cascStorageDirectory, targetRelative);
            std::vector<uint8_t> content;
            std::string copyError;

            if (!readFileWhole(source, content, copyError))
            {
                out.warnings.push_back(
                    targetRelative + ": metadata copy failed: " +
                    copyError);
                continue;
            }

            if (!makeParentDirectories(target, copyError) ||
                !writeFileWhole(target, content, copyError))
            {
                out.state = "failed";
                errorOut = targetRelative + ": " + copyError;
                return false;
            }
        }

        // Completeness: the storage can only open when the encoding and
        // root records are present in the index.
        out.metadataComplete = !metadataPrefixes.empty();

        for (size_t i = 0; i < metadataPrefixes.size(); ++i)
        {
            std::vector<uint8_t> keyBytes;

            if (!decodeHex(metadataPrefixes[i], keyBytes) ||
                keyBytes.size() < kCascIndexKeyLength)
            {
                out.metadataComplete = false;
                out.warnings.push_back(
                    "well-known metadata key is not valid hex: " +
                    metadataPrefixes[i]);
                continue;
            }

            bool found = false;

            for (size_t e = 0; e < writtenEntries.size() && !found; ++e)
            {
                found = std::memcmp(
                    writtenEntries[e].key, keyBytes.data(),
                    kCascIndexKeyLength) == 0;
            }

            if (!found)
            {
                out.metadataComplete = false;
                out.warnings.push_back(
                    "well-known metadata record missing from the "
                    "storage index: " + metadataPrefixes[i].substr(0, 18));
            }
        }

        if (out.recordsSkippedUnusable > 0)
        {
            std::ostringstream message;
            message << out.recordsSkippedUnusable
                << " indexed record(s) were not acquired or do not carry "
                "a BLTE header span and were not written";
            out.warnings.push_back(message.str());
        }

        if (out.recordsReconstructed > 0)
        {
            out.storageKind =
                "CascLib-compatible reconstructed-header storage";
        }
        else if (!syntheticRecords.empty())
        {
            out.storageKind =
                "CascLib-compatible synthetic-header storage";
        }
        else
        {
            out.storageKind = "verified-record storage";
        }

        if (out.metadataComplete && out.recordsSkippedUnusable == 0)
            out.state = "complete";
        else
            out.state = "partial";

        return true;
    }

    std::string renderBuildInfoText(const SessionResult& result)
    {
        const std::string installKey =
            result.buildConfig.install.empty()
            ? std::string()
            : result.buildConfig.install[0];

        std::ostringstream info;
        info << "Branch!STRING:0|Active!DEC:1|Build Key!HEX:16|"
            "CDN Key!HEX:16|Install Key!HEX:16|IM Size!DEC:4|"
            "CDN Path!STRING:0|CDN Urls!STRING:0|Tags!STRING:0|"
            "Version!STRING:0\n";
        info << (result.versions.region.empty()
                ? std::string("us")
                : result.versions.region)
            << "|1|" << result.buildConfigHash
            << "|" << result.cdnConfigHash
            << "|" << installKey
            << "|0|" << result.cdns.path
            << "|" << (result.cdns.hosts.empty()
                ? std::string()
                : result.cdns.hosts[0])
            << "|" << "Windows x86_64"
            << "|" << result.versions.versionsName
            << "\n";

        return info.str();
    }

    std::string renderCascStorageManifest(
        const CliOptions& options,
        const SessionResult& result,
        const CascStorageResult& storage,
        const std::string& timestampUtc)
    {
        std::ostringstream json;
        json << "{\n";
        json << "  \"tool\": \"bfa_cdn_downloader\",\n";
        json << "  \"generated_utc\": \"" << jsonEscape(timestampUtc)
             << "\",\n";
        json << "  \"staging_directory\": \""
             << jsonEscape(workspaceRoot(options)) << "\",\n";
        json << "  \"build_id\": \"" << jsonEscape(result.versions.buildId)
             << "\",\n";
        json << "  \"versions_name\": \""
             << jsonEscape(result.versions.versionsName) << "\",\n";
        json << "  \"storage_directory\": \""
             << jsonEscape(storage.rootDirectory) << "\",\n";
        json << "  \"state\": \"" << jsonEscape(storage.state) << "\",\n";
        json << "  \"storage_kind\": \""
             << jsonEscape(storage.storageKind) << "\",\n";
        json << "  \"native_compatibility\": "
                "\"not claimed (CascLib readback only)\",\n";
        json << "  \"metadata_complete\": "
             << (storage.metadataComplete ? "true" : "false") << ",\n";
        json << "  \"records\": {\n";
        json << "    \"considered\": " << storage.recordsConsidered
             << ",\n";
        json << "    \"planned\": " << storage.recordsPlanned << ",\n";
        json << "    \"written\": " << storage.recordsWritten << ",\n";
        json << "    \"skipped_unusable\": "
             << storage.recordsSkippedUnusable << ",\n";
        json << "    \"exact_duplicates\": " << storage.exactDuplicates
             << ",\n";
        json << "    \"bytes\": " << storage.recordBytes << "\n";
        json << "  },\n";
        json << "  \"archives_written\": " << storage.archivesWritten
             << ",\n";
        json << "  \"indexes\": {\n";
        json << "    \"files\": " << storage.indexFilesWritten << ",\n";
        json << "    \"populated_buckets\": " << storage.populatedBuckets
             << ",\n";
        json << "    \"empty_buckets\": " << storage.emptyBuckets
             << ",\n";
        json << "    \"bytes\": " << storage.indexBytes << "\n";
        json << "  },\n";
        json << "  \"reconstructed\": {\n";
        json << "    \"written\": " << storage.recordsReconstructed
             << ",\n";
        json << "    \"rejected_identity\": "
             << storage.recordsRejectedIdentity << ",\n";
        json << "    \"rejected_samples\": [";

        for (size_t i = 0;
             i < storage.rejectedRecordSamples.size(); ++i)
        {
            if (i != 0)
                json << ",";

            json << "\n      \""
                 << jsonEscape(storage.rejectedRecordSamples[i])
                 << "\"";
        }

        if (!storage.rejectedRecordSamples.empty())
            json << "\n    ";

        json << "],\n";
        json << "    \"records\": [";

        for (size_t i = 0;
             i < storage.reconstructedRecords.size(); ++i)
        {
            const CascReconstructedRecordInfo& record =
                storage.reconstructedRecords[i];

            if (i != 0)
                json << ",";

            json << "\n      {\n";
            json << "        \"ekey\": \"" << jsonEscape(record.ekey)
                 << "\",\n";
            json << "        \"ckey\": \"" << jsonEscape(record.ckey)
                 << "\",\n";
            json << "        \"decoded_size\": " << record.decodedSize
                 << ",\n";
            json << "        \"cdn_encoded_size\": "
                 << record.cdnEncodedSize << ",\n";
            json << "        \"local_record_size\": "
                 << record.localRecordSize << ",\n";
            json << "        \"archive\": " << record.archiveIndex
                 << ",\n";
            json << "        \"offset\": " << record.archiveOffset
                 << ",\n";
            json << "        \"source_offset\": " << record.sourceOffset
                 << ",\n";
            json << "        \"source\": \"verified CDN payload + "
                    "reconstructed local header\",\n";
            json << "        \"checksum\": \"00000000\",\n";
            json << "        \"checksum_status\": \""
                 << jsonEscape(record.checksumStatus) << "\",\n";
            json << "        \"verification\": \""
                 << jsonEscape(record.verification) << "\"\n";
            json << "      }";
        }

        if (!storage.reconstructedRecords.empty())
            json << "\n    ";

        json << "]\n";
        json << "  },\n";
        json << "  \"synthetic\": {\n";
        json << "    \"written\": " << storage.syntheticWritten << ",\n";
        json << "    \"skipped_existing\": "
             << storage.syntheticSkippedExisting << ",\n";
        json << "    \"records\": [";

        for (size_t i = 0; i < storage.syntheticRecords.size(); ++i)
        {
            const CascSyntheticRecordInfo& record =
                storage.syntheticRecords[i];

            if (i != 0)
                json << ",";

            json << "\n      {\n";
            json << "        \"role\": \"" << jsonEscape(record.role)
                 << "\",\n";
            json << "        \"ckey\": \"" << jsonEscape(record.ckey)
                 << "\",\n";
            json << "        \"ekey\": \"" << jsonEscape(record.ekey)
                 << "\",\n";
            json << "        \"decoded_size\": " << record.decodedSize
                 << ",\n";
            json << "        \"cdn_encoded_size\": "
                 << record.cdnEncodedSize << ",\n";
            json << "        \"local_record_size\": "
                 << record.localRecordSize << ",\n";
            json << "        \"archive\": " << record.archiveIndex
                 << ",\n";
            json << "        \"offset\": " << record.archiveOffset
                 << ",\n";
            json << "        \"header_type\": \"synthetic\",\n";
            json << "        \"field_14\": "
                 << static_cast<unsigned>(record.field14) << ",\n";
            json << "        \"field_15\": "
                 << static_cast<unsigned>(record.field15) << ",\n";
            json << "        \"jenkins\": \""
                 << (record.jenkinsOk ? "verified" : "failed")
                 << "\",\n";
            json << "        \"checksum\": \""
                 << jsonEscape(record.checksumHex) << "\",\n";
            json << "        \"checksum_status\": \""
                 << jsonEscape(record.checksumStatus) << "\",\n";
            json << "        \"verification\": \""
                 << jsonEscape(record.verification) << "\",\n";
            json << "        \"reason\": \""
                 << jsonEscape(record.reason) << "\"\n";
            json << "      }";
        }

        if (!storage.syntheticRecords.empty())
            json << "\n    ";

        json << "]\n";
        json << "  },\n";
        json << "  \"warnings\": [";

        for (size_t i = 0; i < storage.warnings.size(); ++i)
        {
            if (i != 0)
                json << ",";

            json << "\n    \"" << jsonEscape(storage.warnings[i])
                 << "\"";
        }

        if (!storage.warnings.empty())
            json << "\n  ";

        json << "],\n";
        json << "  \"error\": \"" << jsonEscape(storage.error) << "\"\n";
        json << "}\n";
        return json.str();
    }
}
