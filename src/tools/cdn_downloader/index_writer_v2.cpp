#include "index_writer_v2.hpp"

#include "jenkins_hash.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>

namespace cdn_downloader
{
    namespace
    {
        const size_t kGuardedBlockSize = 8;
        const size_t kHeaderSize = 16;
        const size_t kHeaderPadding = 8;
        const size_t kEntrySize = 18;
        const size_t kPrefixSize =
            kGuardedBlockSize + kHeaderSize + kHeaderPadding +
            kGuardedBlockSize;

        void putU16Le(std::vector<uint8_t>& out, uint16_t value)
        {
            out.push_back(static_cast<uint8_t>(value & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
        }

        void putU32Le(std::vector<uint8_t>& out, uint32_t value)
        {
            out.push_back(static_cast<uint8_t>(value & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
            out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
        }

        void putU64Le(std::vector<uint8_t>& out, uint64_t value)
        {
            for (int i = 0; i < 8; ++i)
            {
                out.push_back(
                    static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
            }
        }

        uint32_t readU32Le(const uint8_t* data)
        {
            return static_cast<uint32_t>(data[0]) |
                (static_cast<uint32_t>(data[1]) << 8) |
                (static_cast<uint32_t>(data[2]) << 16) |
                (static_cast<uint32_t>(data[3]) << 24);
        }

        bool allZero(const uint8_t* data, size_t length)
        {
            for (size_t i = 0; i < length; ++i)
            {
                if (data[i] != 0)
                    return false;
            }

            return true;
        }

        // The client sorts by the 9-byte truncated key and permits equal
        // neighbours: truncation makes collisions possible, and the captured
        // fixture contains two such pairs (1234 entries, 1232 distinct keys).
        bool keysNonDescending(const std::vector<V2IndexEntry>& entries)
        {
            for (size_t i = 1; i < entries.size(); ++i)
            {
                const int order = std::memcmp(
                    entries[i - 1].key, entries[i].key, 9);

                if (order > 0)
                    return false;
            }

            return true;
        }

        // Chained rollup over every entry, as the client and CascLib compute
        // the guarded-block hash.
        uint32_t entryBlockHash(const std::vector<uint8_t>& entries)
        {
            uint32_t high = 0;
            uint32_t low = 0;

            for (size_t offset = 0; offset + kEntrySize <= entries.size();
                offset += kEntrySize)
            {
                jenkins::hashlittle2(
                    entries.data() + offset, kEntrySize, &high, &low);
            }

            return high;
        }

        uint32_t entryBlockHashBlizzget(const std::vector<uint8_t>& entries)
        {
            uint32_t value = 0;

            for (size_t offset = 0; offset + kEntrySize <= entries.size();
                offset += kEntrySize)
            {
                value = jenkins::hashlittle(
                    entries.data() + offset, kEntrySize, value);
            }

            return value;
        }
    }

    V2IndexParameters::V2IndexParameters()
        : indexVersion(7),
          bucketIndex(0),
          extraBytes(0),
          encodedSizeLength(4),
          storageOffsetLength(5),
          ekeyLength(9),
          fileOffsetBits(30),
          segmentSize(0x000000FFC0000000ULL),
          pageSize(65536)
    {
    }

    V2IndexParameters defaultV2IndexParameters()
    {
        return V2IndexParameters();
    }

    std::string v2IndexFileName(uint8_t bucket, uint32_t subIndexVersion)
    {
        static const char digits[] = "0123456789abcdef";

        std::string name;
        name.push_back(digits[(bucket >> 4) & 0x0F]);
        name.push_back(digits[bucket & 0x0F]);

        char versionText[16];
        std::snprintf(versionText, sizeof(versionText), "%08x",
            subIndexVersion);
        name += versionText;
        name += ".idx";
        return name;
    }

    bool buildV2Index(
        const V2IndexParameters& parameters,
        const std::vector<V2IndexEntry>& entries,
        std::vector<uint8_t>& out,
        std::string& errorOut)
    {
        out.clear();
        errorOut.clear();

        if (parameters.indexVersion != 7)
        {
            errorOut = "index version must be 7";
            return false;
        }

        if (parameters.extraBytes != 0)
        {
            errorOut = "extraBytes must be 0";
            return false;
        }

        if (parameters.encodedSizeLength != 4 ||
            parameters.storageOffsetLength != 5 ||
            parameters.ekeyLength != 9)
        {
            errorOut =
                "entry field lengths must be 4/5/9 (encoded size, storage "
                "offset, ekey)";
            return false;
        }

        if (parameters.bucketIndex > 0x0F)
        {
            errorOut = "bucket index must be 0..15";
            return false;
        }

        if (parameters.fileOffsetBits == 0 ||
            parameters.fileOffsetBits > 32)
        {
            errorOut = "fileOffsetBits must be 1..32";
            return false;
        }

        // The 40-bit storage field is split into segment index and offset.
        const unsigned remainingBits = 40 - parameters.fileOffsetBits;

        if (remainingBits < 8)
        {
            errorOut =
                "fileOffsetBits leaves fewer than 8 bits for the segment "
                "index";
            return false;
        }

        if (parameters.pageSize <= kPrefixSize)
        {
            errorOut = "page size too small to hold the index prefix";
            return false;
        }

        if (!keysNonDescending(entries))
        {
            errorOut =
                "entries must be supplied in non-descending key order "
                "(the client sorts by the 9-byte key and allows equal "
                "neighbours)";
            return false;
        }

        const size_t capacity =
            (parameters.pageSize - kPrefixSize) / kEntrySize;

        if (entries.size() > capacity)
        {
            errorOut =
                "entry set needs more than one index page; the multi-page "
                "variant is not implemented";
            return false;
        }

        std::vector<uint8_t> entriesBytes;
        entriesBytes.reserve(entries.size() * kEntrySize);

        for (size_t i = 0; i < entries.size(); ++i)
        {
            const V2IndexEntry& entry = entries[i];

            if (entry.segment >= (1u << remainingBits))
            {
                errorOut = "segment index does not fit the header field";
                return false;
            }

            const uint64_t offsetLimit =
                static_cast<uint64_t>(1) << parameters.fileOffsetBits;

            if (static_cast<uint64_t>(entry.offsetInSegment) >= offsetLimit)
            {
                errorOut = "offset does not fit fileOffsetBits";
                return false;
            }

            entriesBytes.insert(
                entriesBytes.end(), entry.key, entry.key + 9);

            const uint64_t position =
                (static_cast<uint64_t>(entry.segment)
                    << parameters.fileOffsetBits) |
                static_cast<uint64_t>(entry.offsetInSegment);

            for (int shift = 32; shift >= 0; shift -= 8)
            {
                entriesBytes.push_back(
                    static_cast<uint8_t>((position >> shift) & 0xFF));
            }

            // Little-endian, as measured on the client's own files.
            putU32Le(entriesBytes, entry.encodedSize);
        }

        std::vector<uint8_t> header;
        header.reserve(kHeaderSize);
        putU16Le(header, parameters.indexVersion);
        header.push_back(parameters.bucketIndex);
        header.push_back(parameters.extraBytes);
        header.push_back(parameters.encodedSizeLength);
        header.push_back(parameters.storageOffsetLength);
        header.push_back(parameters.ekeyLength);
        header.push_back(parameters.fileOffsetBits);
        putU64Le(header, parameters.segmentSize);

        out.reserve(parameters.pageSize);

        putU32Le(out, static_cast<uint32_t>(header.size()));
        putU32Le(out, jenkins::hashlittle(header.data(), header.size()));
        out.insert(out.end(), header.begin(), header.end());
        out.insert(out.end(), kHeaderPadding, 0x00);
        putU32Le(out, static_cast<uint32_t>(entriesBytes.size()));
        putU32Le(out, entryBlockHash(entriesBytes));
        out.insert(out.end(), entriesBytes.begin(), entriesBytes.end());
        out.resize(parameters.pageSize, 0x00);
        return true;
    }

    bool writeV2IndexFile(
        const std::string& path,
        const V2IndexParameters& parameters,
        const std::vector<V2IndexEntry>& entries,
        std::string& errorOut)
    {
        std::vector<uint8_t> bytes;

        if (!buildV2Index(parameters, entries, bytes, errorOut))
            return false;

        // Refuse to replace a file whose content differs: the caller must
        // decide explicitly before overwriting client storage.
        std::ifstream existing(path.c_str(), std::ios::binary);

        if (existing.is_open())
        {
            std::vector<uint8_t> current(
                (std::istreambuf_iterator<char>(existing)),
                std::istreambuf_iterator<char>());
            existing.close();

            if (current != bytes)
            {
                errorOut =
                    "refusing to overwrite an existing index with "
                    "different content: " + path;
                return false;
            }

            return true;
        }

        const std::string temporary = path + ".tmp";

        {
            std::ofstream stream(
                temporary.c_str(),
                std::ios::binary | std::ios::trunc);

            if (!stream.is_open())
            {
                errorOut = "cannot open temporary index file: " + temporary;
                return false;
            }

            stream.write(
                reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));

            if (!stream.good())
            {
                errorOut = "failed to write temporary index file";
                return false;
            }
        }

        if (std::rename(temporary.c_str(), path.c_str()) != 0)
        {
            std::remove(temporary.c_str());
            errorOut = "failed to rename index into place: " + path;
            return false;
        }

        return true;
    }

    bool parseV2Index(
        const std::vector<uint8_t>& data,
        V2IndexInfo& infoOut,
        std::string& errorOut)
    {
        infoOut = V2IndexInfo();
        errorOut.clear();

        if (data.size() < kPrefixSize)
        {
            errorOut = "index file smaller than its prefix";
            return false;
        }

        const uint32_t headerBlockSize = readU32Le(data.data());
        const uint32_t headerBlockHash = readU32Le(data.data() + 4);

        if (headerBlockSize != kHeaderSize)
        {
            errorOut = "unexpected guarded header block size";
            return false;
        }

        const uint8_t* header = data.data() + kGuardedBlockSize;

        if (jenkins::hashlittle(header, kHeaderSize) != headerBlockHash)
        {
            errorOut = "guarded header block hash mismatch";
            return false;
        }

        V2IndexParameters parameters;
        parameters.indexVersion = static_cast<uint8_t>(
            header[0] | (header[1] << 8));
        parameters.bucketIndex = header[2];
        parameters.extraBytes = header[3];
        parameters.encodedSizeLength = header[4];
        parameters.storageOffsetLength = header[5];
        parameters.ekeyLength = header[6];
        parameters.fileOffsetBits = header[7];

        uint64_t segmentSize = 0;

        for (int i = 0; i < 8; ++i)
            segmentSize |= static_cast<uint64_t>(header[8 + i]) << (8 * i);

        parameters.segmentSize = segmentSize;
        parameters.pageSize = data.size();

        if (parameters.indexVersion != 7 ||
            parameters.extraBytes != 0 ||
            parameters.encodedSizeLength != 4 ||
            parameters.storageOffsetLength != 5 ||
            parameters.ekeyLength != 9)
        {
            errorOut =
                "unsupported index header (version or entry field lengths)";
            return false;
        }

        const uint8_t* padding = header + kHeaderSize;

        if (!allZero(padding, kHeaderPadding))
        {
            errorOut = "index header padding is not zero";
            return false;
        }

        const uint8_t* entryBlock = padding + kHeaderPadding;
        const uint32_t entryBlockSize = readU32Le(entryBlock);
        const uint32_t declaredEntryHash = readU32Le(entryBlock + 4);

        if (entryBlockSize % kEntrySize != 0)
        {
            errorOut = "entry block size is not a multiple of 18";
            return false;
        }

        const size_t entriesStart = kPrefixSize;
        const size_t entriesEnd = entriesStart + entryBlockSize;

        if (entriesEnd > data.size())
        {
            errorOut = "entry block runs past the end of the file";
            return false;
        }

        std::vector<uint8_t> entries(
            data.begin() + static_cast<std::ptrdiff_t>(entriesStart),
            data.begin() + static_cast<std::ptrdiff_t>(entriesEnd));

        if (entryBlockHash(entries) != declaredEntryHash &&
            entryBlockHashBlizzget(entries) != declaredEntryHash)
        {
            errorOut = "guarded entry block hash mismatch";
            return false;
        }

        const uint64_t offsetLimit =
            static_cast<uint64_t>(1) << parameters.fileOffsetBits;

        for (size_t offset = 0; offset < entries.size();
            offset += kEntrySize)
        {
            V2IndexEntry entry;
            std::memcpy(entry.key, entries.data() + offset, 9);

            uint64_t position = 0;

            for (int i = 0; i < 5; ++i)
            {
                position = (position << 8) |
                    static_cast<uint64_t>(entries[offset + 9 + i]);
            }

            entry.offsetInSegment = static_cast<uint32_t>(
                position & (offsetLimit - 1));
            entry.segment = static_cast<uint8_t>(
                position >> parameters.fileOffsetBits);
            entry.encodedSize = readU32Le(entries.data() + offset + 14);

            infoOut.entries.push_back(entry);
        }

        for (size_t i = 1; i < infoOut.entries.size(); ++i)
        {
            if (std::memcmp(
                    infoOut.entries[i - 1].key,
                    infoOut.entries[i].key, 9) > 0)
            {
                errorOut = "index entries are not in non-descending key order";
                return false;
            }
        }

        if (!allZero(data.data() + entriesEnd, data.size() - entriesEnd))
        {
            errorOut = "non-zero bytes after the entry block";
            return false;
        }

        infoOut.parameters = parameters;
        infoOut.entryBlockSize = entryBlockSize;
        infoOut.entryBlockHash = declaredEntryHash;
        return true;
    }
}
