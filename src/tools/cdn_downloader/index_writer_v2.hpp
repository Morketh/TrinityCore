#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cdn_downloader
{
    // One entry of a local CASC storage index (Data/data/<bucket><version>.idx).
    //
    // The 11.x on-disk layout is 18 bytes: the first 9 bytes of the encoded
    // key, the storage position as 5 big-endian bytes (segment index in the
    // high bits, offset inside the segment in the low `fileOffsetBits` bits),
    // and the encoded size as 4 LITTLE-endian bytes.
    //
    // The little-endian size field was measured, not assumed: across the 1234
    // entries of the captured 0200000009.idx, every entry is consistent with a
    // little-endian size and 97 are consistent with a big-endian one. CascLib
    // reads the same field little-endian (CascIndexFiles.cpp, "EncodedSize =
    // ConvertBytesToInteger_4_LE(...)") even though its struct comment says
    // big-endian.
    struct V2IndexEntry
    {
        uint8_t key[9];
        uint8_t segment;
        uint32_t offsetInSegment;
        uint32_t encodedSize;
    };

    // Header fields of FILE_INDEX_HEADER_V2 as observed in 11.2.5 storage.
    // EncodedSizeLength, StorageOffsetLength and EKeyLength are fixed by the
    // format; fileOffsetBits and segmentSize are carried through because the
    // captured client file stores them and the writer must reproduce them
    // exactly rather than substitute defaults.
    struct V2IndexParameters
    {
        uint8_t indexVersion;         // observed: 7
        uint8_t bucketIndex;          // 0x00..0x0F
        uint8_t extraBytes;           // observed: 0
        uint8_t encodedSizeLength;    // 4
        uint8_t storageOffsetLength;  // 5
        uint8_t ekeyLength;           // 9
        uint8_t fileOffsetBits;       // observed: 30
        uint64_t segmentSize;         // observed: 0xFFC0000000
        size_t pageSize;              // observed: 65536

        V2IndexParameters();
    };

    // Default parameters matching the captured 11.2.5 client file.
    V2IndexParameters defaultV2IndexParameters();

    // Serialises a complete single-page index. Deterministic: entries must be
    // supplied in non-descending key order (equal keys are legal, because the
    // 9-byte truncation collides on real data), and the file is
    // zero-padded to pageSize, so identical input always yields identical
    // bytes.
    //
    // Fails with an explicit error when the set does not fit one page; the
    // multi-page (per-entry guarded, 4096-byte page) variant is not
    // implemented because no captured multi-page file exists to validate it
    // against.
    bool buildV2Index(
        const V2IndexParameters& parameters,
        const std::vector<V2IndexEntry>& entries,
        std::vector<uint8_t>& out,
        std::string& errorOut);

    // Writes the index atomically (temporary file in the same directory, then
    // rename). Refuses to overwrite an existing file whose bytes differ.
    bool writeV2IndexFile(
        const std::string& path,
        const V2IndexParameters& parameters,
        const std::vector<V2IndexEntry>& entries,
        std::string& errorOut);

    struct V2IndexInfo
    {
        V2IndexParameters parameters;
        std::vector<V2IndexEntry> entries;
        uint32_t entryBlockSize;
        uint32_t entryBlockHash;
    };

    // Parses and fully verifies a single-page index: both guarded blocks, the
    // header fields, the entry width implied by the header, and the zero
    // padding after the entry block.
    bool parseV2Index(
        const std::vector<uint8_t>& data,
        V2IndexInfo& infoOut,
        std::string& errorOut);

    // Name of an index file for a bucket, as the client writes it:
    // "%02x" + "%08x" + ".idx".
    std::string v2IndexFileName(uint8_t bucket, uint32_t subIndexVersion);
}
