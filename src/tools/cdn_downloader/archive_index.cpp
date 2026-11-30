#include "archive_index.hpp"
#include "hash_utils.hpp"

#include <cstring>

namespace cdn_downloader
{
    namespace
    {
        uint64_t readBeUnsigned(
            const uint8_t* data,
            size_t length)
        {
            uint64_t value = 0;

            for (size_t i = 0; i < length; ++i)
                value = (value << 8) | data[i];

            return value;
        }

        uint32_t readU32Le(const uint8_t* data)
        {
            return static_cast<uint32_t>(data[0]) |
                (static_cast<uint32_t>(data[1]) << 8) |
                (static_cast<uint32_t>(data[2]) << 16) |
                (static_cast<uint32_t>(data[3]) << 24);
        }

        uint32_t readU32Be(const uint8_t* data)
        {
            return (static_cast<uint32_t>(data[0]) << 24) |
                (static_cast<uint32_t>(data[1]) << 16) |
                (static_cast<uint32_t>(data[2]) << 8) |
                static_cast<uint32_t>(data[3]);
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
    }

    // Footer layout verified byte-for-byte against real build 35662
    // archive indices (hashBytes = 8, footer size 0x1C):
    //   [0x00..0x07] tocHash
    //   [0x08]       formatRevision (1)
    //   [0x09]       flags0 (0)
    //   [0x0A]       flags1 (0)
    //   [0x0B]       blockSizeKBytes (4)
    //   [0x0C]       offsetBytes (4)
    //   [0x0D]       sizeBytes (4)
    //   [0x0E]       keyBytes (16)
    //   [0x0F]       hashBytes (8)
    //   [0x10..0x13] numElements (little-endian in 8.3.7; big-endian
    //                accepted as a fallback for older builds)
    //   [0x14..0x1B] footerHash = MD5(footer[0x08..0x13] + 8 zero
    //                bytes)[:8]
    // File layout: [blockCount data blocks][blockCount*keyBytes TOC
    // last-EKeys][blockCount*hashBytes TOC block MD5s][footer].
    // Archive name == MD5(footer bytes) - verified against 400 of
    // 400 sampled real index files of the prepared client.

    bool parseAndVerifyArchiveIndex(
        const std::vector<uint8_t>& data,
        const std::string& expectedArchiveHashHex,
        ArchiveIndexInfo& infoOut,
        std::string& errorOut)
    {
        infoOut = ArchiveIndexInfo();
        infoOut.maximumFragmentEnd = 0;
        infoOut.blockCount = 0;

        const size_t footerSize = 0x1C;
        const size_t hashBytes = 8;

        if (data.size() < footerSize + 24)
        {
            errorOut = "index file too small to contain a footer";
            return false;
        }

        const size_t footerOffset = data.size() - footerSize;
        const uint8_t* footer = data.data() + footerOffset;

        ArchiveIndexFooter parsedFooter;
        parsedFooter.formatRevision = footer[8];
        parsedFooter.blockSizeKBytes = footer[11];
        parsedFooter.offsetBytes = footer[12];
        parsedFooter.sizeBytes = footer[13];
        parsedFooter.keyBytes = footer[14];
        parsedFooter.hashBytes = footer[15];

        if (parsedFooter.formatRevision != 1 ||
            parsedFooter.hashBytes != hashBytes)
        {
            errorOut =
                "unsupported index footer (revision/hashBytes); "
                "only formatRevision 1 with 8-byte hashes is implemented";
            return false;
        }

        if (parsedFooter.keyBytes < 9 ||
            parsedFooter.keyBytes > 16 ||
            parsedFooter.sizeBytes == 0 ||
            parsedFooter.sizeBytes > 8 ||
            parsedFooter.offsetBytes > 8 ||
            parsedFooter.blockSizeKBytes == 0)
        {
            errorOut = "implausible index footer field values";
            return false;
        }

        const size_t entrySize =
            static_cast<size_t>(parsedFooter.keyBytes) +
            parsedFooter.sizeBytes + parsedFooter.offsetBytes;
        const size_t blockSize =
            static_cast<size_t>(parsedFooter.blockSizeKBytes) << 10;
        const size_t entriesPerBlock = blockSize / entrySize;

        if (entriesPerBlock == 0)
        {
            errorOut = "index block smaller than one entry";
            return false;
        }

        const size_t bodySize = data.size() - footerSize;
        const size_t blockStride =
            blockSize +
            static_cast<size_t>(parsedFooter.keyBytes) + hashBytes;

        if (bodySize % blockStride != 0)
        {
            errorOut =
                "index body size inconsistent with block layout";
            return false;
        }

        const size_t blockCount = bodySize / blockStride;

        if (blockCount == 0)
        {
            errorOut = "index contains no data blocks";
            return false;
        }

        const uint32_t numElementsLe = readU32Le(footer + 16);
        const uint32_t numElementsBe = readU32Be(footer + 16);
        const uint64_t capacity =
            static_cast<uint64_t>(blockCount) * entriesPerBlock;
        uint32_t numElements = 0;

        if (numElementsLe > 0 && numElementsLe <= capacity)
            numElements = numElementsLe;
        else if (numElementsBe > 0 && numElementsBe <= capacity)
            numElements = numElementsBe;
        else
        {
            errorOut =
                "numElements inconsistent with index capacity";
            return false;
        }

        parsedFooter.numElements = numElements;

        // footerHash: MD5 over footer[8..20) with the footerHash
        // field zeroed; first hashBytes of the digest must match.
        std::vector<uint8_t> footerBody(
            footer + 8, footer + 20);
        footerBody.insert(footerBody.end(), hashBytes, 0x00);

        unsigned char footerDigest[16];

        if (!computeMd5(footerBody, footerDigest))
        {
            errorOut = "MD5 failure during footer verification";
            return false;
        }

        if (std::memcmp(footerDigest, footer + 20, hashBytes) != 0)
        {
            errorOut = "index footer checksum mismatch";
            return false;
        }

        // Naming chain: MD5 over the whole footer equals the archive
        // name this index belongs to.
        if (!expectedArchiveHashHex.empty())
        {
            std::vector<uint8_t> footerBytes(
                footer, footer + footerSize);
            std::string footerMd5;

            if (!computeMd5Hex(footerBytes, footerMd5))
            {
                errorOut = "MD5 failure during footer naming check";
                return false;
            }

            if (footerMd5 != expectedArchiveHashHex)
            {
                errorOut =
                    "index footer MD5 does not match the archive "
                    "name";
                return false;
            }
        }

        // Walk the data blocks, verifying TOC checksums and
        // collecting entries.
        const size_t tocOffset = blockCount * blockSize;
        const size_t tocHashesOffset =
            tocOffset +
            blockCount * static_cast<size_t>(parsedFooter.keyBytes);
        size_t collected = 0;

        for (size_t block = 0;
            block < blockCount && collected < numElements; ++block)
        {
            const size_t blockStart = block * blockSize;

            std::vector<uint8_t> blockBytes(
                data.begin() +
                    static_cast<std::ptrdiff_t>(blockStart),
                data.begin() +
                    static_cast<std::ptrdiff_t>(
                        blockStart + blockSize));

            unsigned char blockDigest[16];

            if (!computeMd5(blockBytes, blockDigest))
            {
                errorOut = "MD5 failure during block verification";
                return false;
            }

            const size_t tocHashStart =
                tocHashesOffset + block * hashBytes;

            if (std::memcmp(
                    blockDigest,
                    data.data() + tocHashStart,
                    hashBytes) != 0)
            {
                errorOut = "index data block checksum mismatch";
                return false;
            }

            for (size_t entry = 0;
                entry < entriesPerBlock && collected < numElements;
                ++entry)
            {
                const size_t entryOffset =
                    blockStart + entry * entrySize;
                const uint8_t* key = data.data() + entryOffset;

                if (allZero(key, parsedFooter.keyBytes))
                {
                    errorOut =
                        "zero entry key before numElements reached";
                    return false;
                }

                ArchiveIndexEntry parsedEntry;
                parsedEntry.key.assign(
                    key, key + parsedFooter.keyBytes);
                parsedEntry.encodedSize = readBeUnsigned(
                    key + parsedFooter.keyBytes,
                    parsedFooter.sizeBytes);
                parsedEntry.archiveOffset = readBeUnsigned(
                    key + parsedFooter.keyBytes +
                        parsedFooter.sizeBytes,
                    parsedFooter.offsetBytes);

                const uint64_t fragmentEnd =
                    parsedEntry.archiveOffset +
                    parsedEntry.encodedSize;

                if (fragmentEnd > infoOut.maximumFragmentEnd)
                    infoOut.maximumFragmentEnd = fragmentEnd;

                infoOut.entries.push_back(parsedEntry);
                ++collected;
            }
        }

        if (collected != numElements)
        {
            errorOut = "index contains fewer entries than declared";
            return false;
        }

        infoOut.footer = parsedFooter;
        infoOut.blockCount = static_cast<uint32_t>(blockCount);
        return true;
    }
}
