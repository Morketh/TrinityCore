#include "blte.hpp"
#include "hash_utils.hpp"

#include <cstdio>
#include <fstream>

namespace bfa_cdn_downloader
{
    namespace
    {
        uint32_t readU32Be(const unsigned char* data)
        {
            return (static_cast<uint32_t>(data[0]) << 24) |
                (static_cast<uint32_t>(data[1]) << 16) |
                (static_cast<uint32_t>(data[2]) << 8) |
                static_cast<uint32_t>(data[3]);
        }
    }

    bool parseBlteHeader(
        const std::vector<uint8_t>& head,
        BlteHeaderInfo& infoOut,
        std::string& errorOut)
    {
        infoOut = BlteHeaderInfo();
        infoOut.present = false;
        infoOut.headerless = false;
        infoOut.tableFormat = 0;
        infoOut.headerSize = 0;

        if (head.size() < 8)
        {
            errorOut = "file smaller than BLTE header";
            return false;
        }

        if (head[0] != 'B' || head[1] != 'L' ||
            head[2] != 'T' || head[3] != 'E')
        {
            // Not BLTE-framed; not an error by itself.
            errorOut = "not a BLTE file";
            return false;
        }

        infoOut.present = true;
        infoOut.headerSize = readU32Be(head.data() + 4);

        if (infoOut.headerSize == 0)
        {
            infoOut.headerless = true;
            return true;
        }

        if (infoOut.headerSize < 12)
        {
            errorOut = "BLTE headerSize smaller than chunk info";
            return false;
        }

        if (head.size() < infoOut.headerSize)
        {
            errorOut = "truncated BLTE chunk info";
            return false;
        }

        infoOut.tableFormat = head[8];

        if (infoOut.tableFormat != 0xF)
        {
            errorOut = "unsupported BLTE table format";
            return false;
        }

        const uint32_t numBlocks =
            (static_cast<uint32_t>(head[9]) << 16) |
            (static_cast<uint32_t>(head[10]) << 8) |
            static_cast<uint32_t>(head[11]);

        if (numBlocks == 0)
        {
            errorOut = "BLTE file declares zero blocks";
            return false;
        }

        const uint64_t expectedHeaderSize =
            12ull + 24ull * numBlocks;

        if (expectedHeaderSize != infoOut.headerSize)
        {
            errorOut = "BLTE headerSize inconsistent with block count";
            return false;
        }

        for (uint32_t i = 0; i < numBlocks; ++i)
        {
            const size_t offset = 12 + 24 * static_cast<size_t>(i);
            BlteBlockInfo block;
            block.rawSize = readU32Be(head.data() + offset);
            block.logicalSize = readU32Be(head.data() + offset + 4);

            for (size_t b = 0; b < 16; ++b)
                block.hash[b] = head[offset + 8 + b];

            if (block.rawSize == 0)
            {
                errorOut = "BLTE block with zero raw size";
                return false;
            }

            infoOut.blocks.push_back(block);
        }

        return true;
    }

    bool verifyBlteFile(
        const std::string& path,
        long long expectedSize,
        VerificationLevel& level,
        std::string& errorOut)
    {
        level = VerificationLevel::None;

        std::ifstream input(path.c_str(), std::ios::binary);

        if (!input)
        {
            errorOut = "could not open file for verification";
            return false;
        }

        input.seekg(0, std::ios::end);
        const long long fileSize =
            static_cast<long long>(input.tellg());
        input.seekg(0, std::ios::beg);

        if (expectedSize >= 0 && fileSize != expectedSize)
        {
            errorOut = "size mismatch: expected authoritative size";
            return false;
        }

        if (fileSize < 8)
        {
            // Files this small cannot be BLTE; size was the only
            // authoritative signal.
            level = VerificationLevel::SizeOnly;
            return expectedSize >= 0;
        }

        std::vector<uint8_t> head(static_cast<size_t>(fileSize));

        if (fileSize <= 8 * 1024 * 1024)
        {
            input.read(
                reinterpret_cast<char*>(head.data()),
                static_cast<std::streamsize>(fileSize));

            if (static_cast<long long>(input.gcount()) != fileSize)
            {
                errorOut = "short read during verification";
                return false;
            }
        }
        else
        {
            // Large file: read only enough for the header first.
            head.resize(8);
            input.read(
                reinterpret_cast<char*>(head.data()), 8);

            if (input.gcount() != 8)
            {
                errorOut = "short read of BLTE magic";
                return false;
            }
        }

        BlteHeaderInfo info;

        if (!parseBlteHeader(head, info, errorOut))
        {
            if (!info.present)
            {
                // Non-BLTE content: fall back to size verification
                // when an authoritative size was supplied.
                errorOut.clear();

                if (expectedSize >= 0)
                {
                    level = VerificationLevel::SizeOnly;
                    return true;
                }

                errorOut =
                    "no authoritative size and content is not BLTE";
                return false;
            }

            return false;
        }

        if (info.headerless)
        {
            if (expectedSize >= 0)
            {
                level = VerificationLevel::SizeOnly;
                return true;
            }

            errorOut =
                "headerless BLTE without authoritative size cannot "
                "be verified";
            return false;
        }

        if (fileSize > 8 * 1024 * 1024)
        {
            // Re-read the full chunk-info region.
            head.resize(info.headerSize);
            input.clear();
            input.seekg(0, std::ios::beg);
            input.read(
                reinterpret_cast<char*>(head.data()),
                static_cast<std::streamsize>(info.headerSize));

            if (static_cast<size_t>(input.gcount()) !=
                info.headerSize)
            {
                errorOut = "short read of BLTE chunk info";
                return false;
            }

            BlteHeaderInfo fullInfo;

            if (!parseBlteHeader(head, fullInfo, errorOut))
                return false;

            info = fullInfo;
        }

        // Stream every block and verify its MD5 (mode byte included).
        input.clear();
        input.seekg(
            static_cast<std::streamoff>(info.headerSize),
            std::ios::beg);

        uint64_t totalRaw = 0;
        std::vector<uint8_t> buffer(64 * 1024);

        for (size_t i = 0; i < info.blocks.size(); ++i)
        {
            const BlteBlockInfo& block = info.blocks[i];
            Md5Streamer md5;
            uint32_t remaining = block.rawSize;

            while (remaining > 0)
            {
                size_t chunk = buffer.size();

                if (chunk > remaining)
                    chunk = remaining;

                input.read(
                    reinterpret_cast<char*>(buffer.data()),
                    static_cast<std::streamsize>(chunk));

                const size_t got =
                    static_cast<size_t>(input.gcount());

                if (got == 0)
                {
                    errorOut =
                        "unexpected end of file inside BLTE block";
                    return false;
                }

                md5.update(buffer.data(), got);
                remaining -= static_cast<uint32_t>(got);
                totalRaw += got;
            }

            std::string frameDigest;

            if (!md5.finish(frameDigest))
            {
                errorOut = "MD5 failure during BLTE verification";
                return false;
            }

            const std::string expected =
                toHexLower(block.hash, 16);

            if (frameDigest != expected)
            {
                errorOut = "BLTE block checksum mismatch";
                return false;
            }
        }

        const long long expectedTotal =
            static_cast<long long>(info.headerSize) +
            static_cast<long long>(totalRaw);

        if (expectedTotal != fileSize)
        {
            errorOut = "trailing data after final BLTE block";
            return false;
        }

        level = VerificationLevel::BlteFrames;
        return true;
    }
}
