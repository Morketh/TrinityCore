#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    struct ArchiveIndexFooter
    {
        uint8_t hashBytes;
        uint8_t formatRevision;
        uint8_t blockSizeKBytes;
        uint8_t offsetBytes;
        uint8_t sizeBytes;
        uint8_t keyBytes;
        uint32_t numElements;
    };

    struct ArchiveIndexEntry
    {
        std::vector<uint8_t> key;
        uint64_t encodedSize;
        uint64_t archiveOffset;
    };

    struct ArchiveIndexInfo
    {
        ArchiveIndexFooter footer;
        std::vector<ArchiveIndexEntry> entries;
        uint64_t maximumFragmentEnd;
        uint32_t blockCount;
    };

    // Fully parses and verifies a CDN archive index (.index) file:
    //   - block/TOC/footer layout consistency;
    //   - per-block MD5 checksums from the TOC;
    //   - footerHash over the footer (with the hash field zeroed);
    //   - MD5(footer) == the archive name (expectedArchiveHashHex,
    //     lowercase, 32 chars) - the authoritative naming chain;
    //   - collects all entries and the maximum (offset + size), which
    //     is the minimum valid size of the referenced archive.
    bool parseAndVerifyArchiveIndex(
        const std::vector<uint8_t>& data,
        const std::string& expectedArchiveHashHex,
        ArchiveIndexInfo& infoOut,
        std::string& errorOut);
}
