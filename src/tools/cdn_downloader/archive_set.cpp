#include "archive_set.hpp"

#include "hash_utils.hpp"

#include <cstdio>

namespace cdn_downloader
{
    namespace
    {
        std::string toLowerHex(const std::vector<uint8_t>& bytes)
        {
            if (bytes.empty())
                return std::string();

            return toHexLower(bytes.data(), bytes.size());
        }
    }

    bool parseGroupIndex(
        const std::vector<uint8_t>& data,
        bool patch,
        const ArchiveSet& set,
        std::vector<GroupIndexEntry>& entriesOut,
        std::string& errorOut)
    {
        entriesOut.clear();
        errorOut.clear();

        ArchiveIndexInfo info;

        // The naming chain does not apply: the object name is an independent
        // ekey, not MD5(footer).
        if (!parseAndVerifyArchiveIndex(
                data, std::string(), info, errorOut))
        {
            return false;
        }

        if (info.footer.keyBytes != 16 ||
            info.footer.sizeBytes != 4 ||
            info.footer.offsetBytes != 6)
        {
            errorOut =
                "merged group index must use 16-byte keys, 4-byte sizes "
                "and 6-byte storage positions";
            return false;
        }

        const size_t archiveCount =
            patch ? set.patchArchives.size() : set.archives.size();

        entriesOut.reserve(info.entries.size());

        for (size_t i = 0; i < info.entries.size(); ++i)
        {
            const ArchiveIndexEntry& raw = info.entries[i];
            const uint64_t position = raw.archiveOffset;

            GroupIndexEntry entry;
            entry.ekeyHex = toLowerHex(raw.key);
            entry.decodedSize = static_cast<uint32_t>(raw.encodedSize);
            entry.archiveIndex = static_cast<uint16_t>(position >> 32);
            entry.archiveOffset = static_cast<uint32_t>(
                position & 0xFFFFFFFFULL);

            if (entry.archiveIndex >= archiveCount)
            {
                char detail[160];
                std::snprintf(
                    detail, sizeof(detail),
                    "group index entry %zu references archive %u, outside "
                    "the %zu-archive set",
                    i, static_cast<unsigned>(entry.archiveIndex),
                    archiveCount);
                errorOut = detail;
                return false;
            }

            entriesOut.push_back(entry);
        }

        return true;
    }

    ArchiveCatalog::ArchiveCatalog(const ArchiveSet& set)
        : set_(set),
          patchRegistered_(set.patchArchives.size(), false),
          archiveRegistered_(set.archives.size(), false)
    {
    }

    std::string ArchiveCatalog::sizeKey(
        bool patch,
        size_t archiveIndex) const
    {
        char text[64];
        std::snprintf(text, sizeof(text), "%d:%zu",
            patch == true ? 1 : 0, archiveIndex);
        return std::string(text);
    }

    bool ArchiveCatalog::addArchiveIndex(
        bool patch,
        size_t archiveIndex,
        const ArchiveIndexInfo& info,
        std::string& errorOut)
    {
        errorOut.clear();

        const size_t archiveCount =
            patch ? set_.patchArchives.size() : set_.archives.size();

        if (archiveIndex >= archiveCount)
        {
            errorOut = "archive index is outside the archive set";
            return false;
        }

        const std::string archiveEkey =
            patch ? set_.patchArchives[archiveIndex]
                  : set_.archives[archiveIndex];

        for (size_t i = 0; i < info.entries.size(); ++i)
        {
            ResolvedLocation location;
            location.patch = patch;
            location.archiveIndex = archiveIndex;
            location.archiveEkey = archiveEkey;
            location.archiveOffset = static_cast<uint32_t>(
                info.entries[i].archiveOffset);
            location.encodedSize = static_cast<uint32_t>(
                info.entries[i].encodedSize);

            if (info.entries[i].archiveOffset > 0xFFFFFFFFULL)
            {
                errorOut =
                    "archive index entry offset exceeds 32 bits; the "
                    "merged group index cannot express this archive";
                return false;
            }

            const std::string key = toLowerHex(info.entries[i].key);
            std::map<std::string, ResolvedLocation>::const_iterator seen =
                byKey_.find(key);

            if (seen != byKey_.end())
            {
                if (seen->second.archiveIndex != archiveIndex ||
                    seen->second.patch != patch ||
                    seen->second.archiveOffset != location.archiveOffset)
                {
                    errorOut =
                        "ekey " + key +
                        " appears in two archives with different positions";
                    return false;
                }

                continue;
            }

            byKey_[key] = location;
        }

        if (patch)
            patchRegistered_[archiveIndex] = true;
        else
            archiveRegistered_[archiveIndex] = true;

        return true;
    }

    bool ArchiveCatalog::crossCheckGroupEntries(
        bool patch,
        const std::vector<GroupIndexEntry>& entries,
        size_t& verifiedOut,
        size_t& unverifiedOut,
        std::string& errorOut) const
    {
        verifiedOut = 0;
        unverifiedOut = 0;
        errorOut.clear();

        const size_t archiveCount =
            patch ? set_.patchArchives.size() : set_.archives.size();

        for (size_t i = 0; i < entries.size(); ++i)
        {
            const GroupIndexEntry& entry = entries[i];

            if (entry.archiveIndex >= archiveCount)
            {
                errorOut = "group entry references an archive outside the set";
                return false;
            }

            const bool registered = patch
                ? patchRegistered_[entry.archiveIndex]
                : archiveRegistered_[entry.archiveIndex];

            if (!registered)
            {
                ++unverifiedOut;
                continue;
            }

            std::map<std::string, ResolvedLocation>::const_iterator found =
                byKey_.find(entry.ekeyHex);

            if (found == byKey_.end())
            {
                errorOut =
                    "group entry for ekey " + entry.ekeyHex +
                    " is absent from the per-archive index that should "
                    "contain it";
                return false;
            }

            if (found->second.archiveIndex != entry.archiveIndex ||
                found->second.archiveOffset != entry.archiveOffset ||
                found->second.encodedSize != entry.decodedSize)
            {
                char detail[320];
                std::snprintf(
                    detail, sizeof(detail),
                    "group entry for ekey %s disagrees with the archive "
                    "index (group: archive %u offset %u size %u; archive "
                    "index: archive %zu offset %u size %u)",
                    entry.ekeyHex.c_str(),
                    static_cast<unsigned>(entry.archiveIndex),
                    entry.archiveOffset, entry.decodedSize,
                    found->second.archiveIndex,
                    found->second.archiveOffset,
                    found->second.encodedSize);
                errorOut = detail;
                return false;
            }

            ++verifiedOut;
        }

        return true;
    }

    bool ArchiveCatalog::resolve(
        const std::string& ekeyHex,
        ResolvedLocation& locationOut,
        std::string& errorOut) const
    {
        errorOut.clear();

        std::map<std::string, ResolvedLocation>::const_iterator found =
            byKey_.find(ekeyHex);

        if (found == byKey_.end())
        {
            errorOut =
                "ekey " + ekeyHex +
                " is not present in any registered archive index";
            return false;
        }

        locationOut = found->second;
        return true;
    }

    void ArchiveCatalog::setArchiveSize(
        bool patch,
        size_t archiveIndex,
        uint64_t size)
    {
        archiveSizes_[sizeKey(patch, archiveIndex)] = size;
    }

    bool ArchiveCatalog::validateFragmentBounds(
        const ResolvedLocation& location,
        std::string& errorOut) const
    {
        errorOut.clear();

        std::map<std::string, uint64_t>::const_iterator found =
            archiveSizes_.find(
                sizeKey(location.patch, location.archiveIndex));

        if (found == archiveSizes_.end())
            return true;

        const uint64_t end =
            static_cast<uint64_t>(location.archiveOffset) +
            static_cast<uint64_t>(location.encodedSize);

        if (end > found->second)
        {
            char detail[220];
            std::snprintf(
                detail, sizeof(detail),
                "fragment at offset %u (size %u) ends past the archive "
                "size %llu",
                location.archiveOffset, location.encodedSize,
                static_cast<unsigned long long>(found->second));
            errorOut = detail;
            return false;
        }

        return true;
    }

    size_t ArchiveCatalog::entryCount() const
    {
        return byKey_.size();
    }

    size_t ArchiveCatalog::archiveCount(bool patch) const
    {
        if (patch)
            return set_.patchArchives.size();

        return set_.archives.size();
    }
}
