#pragma once

#include "archive_index.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace cdn_downloader
{
    // The archive inventory of one CDN configuration entry. The two group
    // keys are optional: `archive-group` and `patch-archive-group` name a
    // merged lookup index over the archives that are already listed, not an
    // additional archive.
    struct ArchiveSet
    {
        std::vector<std::string> archives;
        std::string archiveGroup;
        std::vector<std::string> patchArchives;
        std::string patchArchiveGroup;
    };

    // One entry of a merged group index. The trailing 6 bytes of the on-disk
    // entry are a 16-bit archive index followed by a 32-bit byte offset into
    // that archive. Reading them as one 48-bit number produces values far
    // outside any archive (terabytes) on real 11.2.5 data.
    struct GroupIndexEntry
    {
        std::string ekeyHex;
        uint32_t decodedSize;
        uint16_t archiveIndex;
        uint32_t archiveOffset;
    };

    // Parses a merged group index. The footer dialect is the ordinary archive
    // index dialect (keyBytes 16, sizeBytes 4, offsetBytes 6); the naming
    // chain does not apply because the object name is an independent ekey.
    bool parseGroupIndex(
        const std::vector<uint8_t>& data,
        bool patch,
        const ArchiveSet& set,
        std::vector<GroupIndexEntry>& entriesOut,
        std::string& errorOut);

    struct ResolvedLocation
    {
        bool patch;
        size_t archiveIndex;
        std::string archiveEkey;
        uint32_t archiveOffset;
        uint32_t encodedSize;

        ResolvedLocation()
            : patch(false),
              archiveIndex(0),
              archiveOffset(0),
              encodedSize(0)
        {
        }
    };

    // Resolution index built from verified per-archive indexes. The catalog is
    // authoritative: a group index may confirm what the catalog already says
    // and may reject an inconsistent catalog, but it never invents a location
    // the per-archive indexes do not contain.
    class ArchiveCatalog
    {
    public:
        explicit ArchiveCatalog(const ArchiveSet& set);

        // Registers the verified entries of one archive index.
        bool addArchiveIndex(
            bool patch,
            size_t archiveIndex,
            const ArchiveIndexInfo& info,
            std::string& errorOut);

        // Cross-checks merged group entries against what is already known.
        // Entries whose archive index has not been registered yet are counted
        // as unverified, not as failures; a mismatch against a registered
        // archive is a hard error.
        bool crossCheckGroupEntries(
            bool patch,
            const std::vector<GroupIndexEntry>& entries,
            size_t& verifiedOut,
            size_t& unverifiedOut,
            std::string& errorOut) const;

        // Looks an ekey up in the per-archive indexes.
        bool resolve(
            const std::string& ekeyHex,
            ResolvedLocation& locationOut,
            std::string& errorOut) const;

        // Records the archive size reported by the CDN configuration so
        // fragment bounds can be validated later. Sizes are optional; a
        // location is only rejected when a size is known.
        void setArchiveSize(
            bool patch,
            size_t archiveIndex,
            uint64_t size);

        // Rejects a location whose fragment does not fit inside its archive.
        bool validateFragmentBounds(
            const ResolvedLocation& location,
            std::string& errorOut) const;

        size_t entryCount() const;
        size_t archiveCount(bool patch) const;

    private:
        std::string sizeKey(bool patch, size_t archiveIndex) const;

        ArchiveSet set_;
        std::map<std::string, ResolvedLocation> byKey_;
        std::map<std::string, uint64_t> archiveSizes_;
        std::vector<bool> patchRegistered_;
        std::vector<bool> archiveRegistered_;
    };
}
