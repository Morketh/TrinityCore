#pragma once

#include "cdn_types.hpp"
#include "cli.hpp"
#include "download_session.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    // Local CASC storage writer.
    //
    // Produces a storage layout that the tested CascLib release opens:
    //   <root>/.build.info
    //   <root>/Data/config/<xx>/<yy>/<ckey>      (decoded metadata)
    //   <root>/Data/data/data.%03u               (sparse archive payloads)
    //   <root>/Data/data/%02x%08x.idx            (16 V2 bucket indexes)
    //
    // The writer never invents record bytes. Every index entry points
    // at an exact (offset, encoded size) range of an acquired CDN
    // archive payload, and those bytes are copied verbatim. Records
    // whose range was not acquired, or whose header span does not carry
    // a BLTE payload, are refused rather than synthesized.
    //
    // Format facts this encoder implements (all verified against the
    // tested CascLib release):
    //   - file name:       %02x%08x.idx, bucket and index version
    //   - header guard:    4-byte LE block size (16) + hashlittle(header,16,0)
    //   - V2 header:       version 7, bucket, extra 0, lengths 4/5/9,
    //                      file offset bits 30, segment size 0x4000000000
    //   - header padding:  8 zero bytes
    //   - entry block:     4-byte LE block size (count * 18) + iterative
    //                      hashlittle2 high value over the entries
    //   - entry:           9-byte EKey prefix, 5-byte big-endian
    //                      StorageOffset, 4-byte LE encoded size
    //   - StorageOffset:   (archiveIndex << 30) | recordOffset
    //   - empty bucket:    header + padding + zero fill to 0x7820 bytes
    //   - populated bucket: exactly one guarded entry block

    const uint32_t kCascIndexVersion = 1;
    const size_t kCascIndexFileVersionDigits = 8;
    const size_t kCascBucketCount = 16;
    const size_t kCascEmptyBucketSize = 0x7820;
    const uint8_t kCascFileOffsetBits = 30;
    const uint64_t kCascSegmentSize = 0x4000000000ULL;
    const size_t kCascIndexKeyLength = 9;
    const size_t kCascIndexEntryLength = 18;
    const size_t kCascHeaderAreaLength = 8 + 16 + 8;
    const uint32_t kCascJenkinsInitval = 0x3D6BE971;

    // One index entry exactly as stored in a V2 .idx file.
    struct CascIndexEntry
    {
        uint8_t key[kCascIndexKeyLength];
        uint32_t archiveIndex;
        uint32_t archiveOffset;
        uint32_t encodedSize;

        CascIndexEntry()
            : archiveIndex(0),
              archiveOffset(0),
              encodedSize(0)
        {
            for (size_t i = 0; i < kCascIndexKeyLength; ++i)
                key[i] = 0;
        }
    };

    // A candidate entry plus the acquired payload it is copied from.
    struct CascStorageRecord
    {
        CascIndexEntry entry;
        std::string archiveHash;
        std::string sourcePath;
        bool synthetic;                 // header built for a loose object
        bool reconstructed;             // header rebuilt for an archive record
        std::string ekeyHex;            // full 16-byte EKey, hex
        std::string ckeyHex;            // verified CKey of the payload
        uint32_t sourceOffset;          // original offset in the CDN payload
        uint32_t sourceSize;            // original encoded size on the CDN
        uint64_t decodedSize;           // verified decoded size
        std::vector<uint8_t> blob;      // rebuilt record bytes

        CascStorageRecord()
            : synthetic(false),
              reconstructed(false),
              sourceOffset(0),
              sourceSize(0),
              decodedSize(0)
        {
        }
    };

    // One record whose 30-byte local header was synthesized because the
    // object exists only as a loose CDN object (no archive index entry).
    // One archive record whose local header was reconstructed from the
    // recovered layout; the payload bytes are the untouched CDN object.
    struct CascReconstructedRecordInfo
    {
        std::string ekey;
        std::string ckey;
        uint64_t decodedSize;
        uint64_t cdnEncodedSize;
        uint64_t localRecordSize;
        uint32_t archiveIndex;
        uint64_t archiveOffset;
        uint64_t sourceOffset;
        std::string verification;
        std::string checksumStatus;

        CascReconstructedRecordInfo()
            : decodedSize(0),
              cdnEncodedSize(0),
              localRecordSize(0),
              archiveIndex(0),
              archiveOffset(0),
              sourceOffset(0)
        {
        }
    };

    struct CascSyntheticRecordInfo
    {
        std::string role;               // encoding, root, download, ...
        std::string ckey;
        std::string ekey;
        unsigned long long decodedSize;
        unsigned long long cdnEncodedSize;
        unsigned long long localRecordSize;
        unsigned long long archiveOffset;
        uint32_t archiveIndex;
        uint8_t field14;
        uint8_t field15;
        bool jenkinsOk;
        std::string checksumHex;        // "00000000"
        std::string checksumStatus;
        std::string verification;
        std::string reason;

        CascSyntheticRecordInfo()
            : decodedSize(0),
              cdnEncodedSize(0),
              localRecordSize(0),
              archiveOffset(0),
              archiveIndex(0),
              field14(0),
              field15(0),
              jenkinsOk(false)
        {
        }
    };

    struct CascStorageResult
    {
        bool enabled;
        std::string rootDirectory;
        std::string state;              // "complete", "partial", "failed"
        size_t recordsConsidered;
        size_t recordsPlanned;
        size_t recordsWritten;
        size_t recordsSkippedUnusable;
        size_t exactDuplicates;
        size_t archivesWritten;
        size_t indexFilesWritten;
        size_t populatedBuckets;
        size_t emptyBuckets;
        unsigned long long recordBytes;
        unsigned long long indexBytes;
        bool metadataComplete;
        std::string storageKind;
        size_t syntheticWritten;
        size_t syntheticSkippedExisting;
        std::vector<CascSyntheticRecordInfo> syntheticRecords;
        std::vector<CascReconstructedRecordInfo> reconstructedRecords;
        size_t recordsReconstructed;
        size_t recordsRejectedIdentity;
        std::vector<std::string> rejectedRecordSamples;
        std::vector<std::string> warnings;
        std::string error;

        CascStorageResult()
            : enabled(false),
              recordsConsidered(0),
              recordsPlanned(0),
              recordsWritten(0),
              recordsSkippedUnusable(0),
              exactDuplicates(0),
              archivesWritten(0),
              indexFilesWritten(0),
              populatedBuckets(0),
              emptyBuckets(0),
              recordBytes(0),
              indexBytes(0),
              metadataComplete(false),
              syntheticWritten(0),
              syntheticSkippedExisting(0),
              recordsReconstructed(0),
              recordsRejectedIdentity(0)
        {
        }
    };

    // Canonical index version ("%02x%08x.idx" suffix).
    std::string cascIndexFileName(uint8_t bucket, uint32_t version);

    // Builds the synthetic 30-byte local record header used when the
    // encoded object exists only as a loose CDN object:
    //   [0..15]  EKey byte-reversed
    //   [16..19] encoded size (30 + payload), little-endian
    //   [20]     field_14 = 0
    //   [21]     field_15 = 0
    //   [22..25] hashlittle(header[0..21], 0x3D6BE971), little-endian
    //   [26..29] zero: the offset-bound checksum needs the original CDN
    //            archive offset, which a loose object does not have.
    std::vector<uint8_t> buildSyntheticRecordHeader(
        const std::string& ekeyHex,
        uint32_t encodedSize);

    // Encodes one bucket file. Empty entry lists produce the 0x7820
    // paged-zero form; non-empty lists produce exactly one guarded
    // entry block. Entries must already be sorted and collision-free.
    std::vector<uint8_t> buildCascIndexFile(
        uint8_t bucket,
        const std::vector<CascIndexEntry>& entries);

    // Parses and verifies a bucket file written by buildCascIndexFile
    // (header guard, header fields, entry guard, entry count, bucket).
    // Used by the writer's own post-write verification and by tests.
    bool parseCascIndexFile(
        const std::vector<uint8_t>& data,
        uint8_t expectedBucket,
        std::vector<CascIndexEntry>& entriesOut,
        std::string& errorOut);

    // Preflight over the complete candidate set before anything is
    // written:
    //   - exact duplicates (same key, archive, offset, size) collapse
    //     to one entry;
    //   - two distinct records sharing a nine-byte prefix reject the
    //     whole build (the format cannot represent both, and the
    //     tested reader silently returns the first one);
    //   - conflicting duplicate metadata is rejected as well;
    //   - the output is sorted deterministically by archive, offset and
    //     key.
    bool planCascStorageRecords(
        const std::vector<CascStorageRecord>& input,
        std::vector<CascIndexEntry>& planOut,
        size_t& exactDuplicatesOut,
        std::string& errorOut);

    // Builds the storage from the acquisition staging tree recorded in
    // `result`. The complete plan is validated (collisions, duplicates)
    // before any file is written; archives and indexes are then
    // rewritten. Stale data.%03u files from an earlier, larger run are
    // not deleted.
    bool materializeCascStorage(
        const CliOptions& options,
        const SessionResult& result,
        CascStorageResult& out,
        std::string& errorOut);

    // Renders the storage manifest written next to the storage tree.
    std::string renderCascStorageManifest(
        const CliOptions& options,
        const SessionResult& result,
        const CascStorageResult& storage,
        const std::string& timestampUtc);
}

namespace bfa_cdn_downloader
{
    // Local .build.info text matching the install layout writer.
    std::string renderBuildInfoText(const SessionResult& result);
}
