#include "encoding_table.hpp"

#include "hash_utils.hpp"

#include <algorithm>
#include <cstring>

namespace bfa_cdn_downloader
{
    namespace
    {
        uint16_t readU16Be(const uint8_t* data)
        {
            return static_cast<uint16_t>(
                (static_cast<uint16_t>(data[0]) << 8) |
                static_cast<uint16_t>(data[1]));
        }

        uint32_t readU32Be(const uint8_t* data)
        {
            return (static_cast<uint32_t>(data[0]) << 24) |
                (static_cast<uint32_t>(data[1]) << 16) |
                (static_cast<uint32_t>(data[2]) << 8) |
                static_cast<uint32_t>(data[3]);
        }

        uint64_t readU40Be(const uint8_t* data)
        {
            uint64_t value = 0;

            for (size_t i = 0; i < 5; ++i)
                value = (value << 8) | data[i];

            return value;
        }

        bool md5Matches(
            const std::vector<uint8_t>& data,
            const uint8_t* expected)
        {
            unsigned char digest[16];

            if (!computeMd5(data, digest))
                return false;

            return std::memcmp(digest, expected, 16) == 0;
        }
    }

    bool EncodingTable::parse(
        const std::vector<uint8_t>& decoded,
        std::string& errorOut)
    {
        entries_.clear();
        valid_ = false;
        entryCount_ = 0;
        errorOut.clear();

        const size_t headerSize = 22;

        if (decoded.size() < headerSize)
        {
            errorOut = "encoding file smaller than header";
            return false;
        }

        if (decoded[0] != 'E' || decoded[1] != 'N')
        {
            errorOut = "invalid encoding magic";
            return false;
        }

        if (decoded[2] != 1)
        {
            errorOut = "unsupported encoding version";
            return false;
        }

        const uint8_t ckeySize = decoded[3];
        const uint8_t ekeySize = decoded[4];

        if (ckeySize != 16 || ekeySize != 16)
        {
            errorOut = "unsupported encoding key size";
            return false;
        }

        const uint16_t ckeyPageKB = readU16Be(decoded.data() + 5);
        const uint16_t ekeyPageKB = readU16Be(decoded.data() + 7);
        const uint32_t ckeyPageCount = readU32Be(decoded.data() + 9);
        const uint32_t ekeyPageCount = readU32Be(decoded.data() + 13);
        const uint8_t flags = decoded[17];
        const uint32_t especSize = readU32Be(decoded.data() + 18);

        if (ckeyPageKB == 0 || ekeyPageKB == 0 ||
            ckeyPageCount == 0 || ekeyPageCount == 0 ||
            flags != 0 || especSize == 0)
        {
            errorOut = "invalid encoding header fields";
            return false;
        }

        const uint64_t ckeyPageBytes =
            static_cast<uint64_t>(ckeyPageKB) * 1024;
        const uint64_t ekeyPageBytes =
            static_cast<uint64_t>(ekeyPageKB) * 1024;
        const uint64_t pageIndexEntrySize =
            static_cast<uint64_t>(ckeySize) + 16;

        const uint64_t ckeyIndexOffset = headerSize + especSize;
        const uint64_t ckeyPagesOffset =
            ckeyIndexOffset + static_cast<uint64_t>(ckeyPageCount) *
                pageIndexEntrySize;
        const uint64_t ekeyIndexOffset =
            ckeyPagesOffset + static_cast<uint64_t>(ckeyPageCount) *
                ckeyPageBytes;
        const uint64_t ekeyPagesOffset =
            ekeyIndexOffset + static_cast<uint64_t>(ekeyPageCount) *
                (static_cast<uint64_t>(ekeySize) + 16);
        const uint64_t ownEspecOffset =
            ekeyPagesOffset + static_cast<uint64_t>(ekeyPageCount) *
                ekeyPageBytes;

        if (ckeyIndexOffset > decoded.size() ||
            ckeyPagesOffset > decoded.size() ||
            ekeyIndexOffset > decoded.size() ||
            ekeyPagesOffset > decoded.size() ||
            ownEspecOffset >= decoded.size())
        {
            errorOut = "encoding table layout exceeds file size";
            return false;
        }

        // Every CKey page index entry is [first CKey][page MD5].
        for (uint32_t page = 0; page < ckeyPageCount; ++page)
        {
            const uint64_t indexOffset =
                ckeyIndexOffset +
                static_cast<uint64_t>(page) * pageIndexEntrySize;
            const uint8_t* pageHash =
                decoded.data() + indexOffset + ckeySize;
            const uint64_t pageOffset =
                ckeyPagesOffset +
                static_cast<uint64_t>(page) * ckeyPageBytes;

            std::vector<uint8_t> pageBytes(
                decoded.begin() + static_cast<std::ptrdiff_t>(pageOffset),
                decoded.begin() + static_cast<std::ptrdiff_t>(
                    pageOffset + ckeyPageBytes));

            if (!md5Matches(pageBytes, pageHash))
            {
                errorOut = "CKey page checksum mismatch";
                return false;
            }

            size_t offset = 0;
            bool sawEntry = false;

            while (offset < pageBytes.size())
            {
                const uint8_t ekeyCount = pageBytes[offset];

                if (ekeyCount == 0)
                    break;

                const size_t entryHeaderSize =
                    1 + 5 + ckeySize;
                const size_t entrySize =
                    entryHeaderSize +
                    static_cast<size_t>(ekeyCount) * ekeySize;

                if (offset + entrySize > pageBytes.size())
                {
                    errorOut = "encoding entry crosses page boundary";
                    return false;
                }

                const uint64_t decodedSize =
                    readU40Be(pageBytes.data() + offset + 1);
                const std::string ckey = toHexLower(
                    pageBytes.data() + offset + 6, ckeySize);

                for (uint8_t e = 0; e < ekeyCount; ++e)
                {
                    const size_t ekeyOffset =
                        offset + 6 + ckeySize +
                        static_cast<size_t>(e) * ekeySize;
                    const std::string ekey = toHexLower(
                        pageBytes.data() + ekeyOffset, ekeySize);

                    if (entries_.find(ckey) != entries_.end())
                    {
                        // A CKey may legitimately have more than one
                        // encoded variant with the same decoded size.
                        // Retain every EKey as a fallback candidate;
                        // only a conflicting decoded size is malformed.
                        if (entries_[ckey].decodedSize != decodedSize)
                        {
                            errorOut =
                                "conflicting decoded size for CKey";
                            return false;
                        }

                        if (entries_[ckey].ekeys.end() ==
                            std::find(
                                entries_[ckey].ekeys.begin(),
                                entries_[ckey].ekeys.end(),
                                ekey))
                        {
                            entries_[ckey].ekeys.push_back(ekey);
                        }

                        continue;
                    }
                    EncodingEntry entry;
                    entry.ckey = ckey;
                    entry.ekey = ekey;
                    entry.decodedSize = decodedSize;
                    entry.ekeys.push_back(ekey);
                    entries_[ckey] = entry;
                    ++entryCount_;
                }

                sawEntry = true;
                offset += entrySize;
            }

            if (!sawEntry && page + 1 < ckeyPageCount)
            {
                // Empty pages are not useful and make page lookup
                // ambiguous for this build's fixed-size table.
                errorOut = "empty CKey page before final page";
                return false;
            }
        }

        // Validate the EKey -> ESpec page table as part of proving the
        // encoding payload is complete, even though metadata lookup
        // only needs the CKey table.
        for (uint32_t page = 0; page < ekeyPageCount; ++page)
        {
            const uint64_t indexOffset =
                ekeyIndexOffset +
                static_cast<uint64_t>(page) * (ekeySize + 16);
            const uint8_t* pageHash =
                decoded.data() + indexOffset + ekeySize;
            const uint64_t pageOffset =
                ekeyPagesOffset +
                static_cast<uint64_t>(page) * ekeyPageBytes;

            std::vector<uint8_t> pageBytes(
                decoded.begin() + static_cast<std::ptrdiff_t>(pageOffset),
                decoded.begin() + static_cast<std::ptrdiff_t>(
                    pageOffset + ekeyPageBytes));

            if (!md5Matches(pageBytes, pageHash))
            {
                errorOut = "EKey page checksum mismatch";
                return false;
            }
        }

        if (ownEspecOffset >= decoded.size())
        {
            errorOut = "encoding own ESpec is absent";
            return false;
        }

        valid_ = true;
        return true;
    }

    bool EncodingTable::lookup(
        const std::string& ckey,
        EncodingEntry& entryOut) const
    {
        if (!valid_)
            return false;

        const std::map<std::string, EncodingEntry>::const_iterator it =
            entries_.find(ckey);

        if (it == entries_.end())
            return false;

        entryOut = it->second;
        return true;
    }

    size_t EncodingTable::entryCount() const
    {
        return entryCount_;
    }

    bool EncodingTable::valid() const
    {
        return valid_;
    }
}
