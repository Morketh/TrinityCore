#pragma once

#include "cdn_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    struct BlteBlockInfo
    {
        uint32_t rawSize;
        uint32_t logicalSize;
        unsigned char hash[16];
    };

    struct BlteHeaderInfo
    {
        bool present;          // file starts with the BLTE magic
        bool headerless;       // headerSize == 0: single raw block
        uint8_t tableFormat;   // 0xF (0x10 only in much later games)
        uint32_t headerSize;
        std::vector<BlteBlockInfo> blocks;
    };

    // Parses the BLTE header from the beginning of a file's bytes.
    // `head` must contain at least the first 8 bytes of the file; the
    // full chunk-info region must also be present when headerSize > 0.
    bool parseBlteHeader(
        const std::vector<uint8_t>& head,
        BlteHeaderInfo& infoOut,
        std::string& errorOut);

    // Streams a file on disk and verifies:
    //   - exact size against expectedSize (when >= 0);
    //   - the BLTE header structure;
    //   - the MD5 of every raw block (mode byte included), per the
    //     BLTE specification.
    // On success, `level` reports the strongest verification that was
    // possible: BlteFrames when block hashes were checked, SizeOnly
    // for headerless BLTE or non-BLTE content with a size match.
    bool verifyBlteFile(
        const std::string& path,
        long long expectedSize,
        VerificationLevel& level,
        std::string& errorOut);

    // Decodes the complete BLTE object into memory and verifies every
    // frame hash and the decoded byte count. CKey comparison is the
    // caller's responsibility because it depends on the BuildConfig.
    bool decodeBlteFile(
        const std::string& path,
        long long expectedDecodedSize,
        std::vector<uint8_t>& decodedOut,
        std::string& errorOut);

    bool decodeBlteBuffer(
        const std::vector<uint8_t>& encoded,
        long long expectedDecodedSize,
        std::vector<uint8_t>& decodedOut,
        std::string& errorOut);
}
