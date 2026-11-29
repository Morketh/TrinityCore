#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    struct EncodingEntry
    {
        std::string ckey;
        std::string ekey;
        uint64_t decodedSize;
        std::vector<std::string> ekeys;

        EncodingEntry()
            : decodedSize(0)
        {
        }
    };

    // Parsed NGDP encoding table. The parser validates the complete
    // page structure and page hashes before exposing lookups.
    class EncodingTable
    {
    public:
        bool parse(
            const std::vector<uint8_t>& decoded,
            std::string& errorOut);

        bool lookup(
            const std::string& ckey,
            EncodingEntry& entryOut) const;

        size_t entryCount() const;
        bool valid() const;

    private:
        std::map<std::string, EncodingEntry> entries_;
        bool valid_;
        size_t entryCount_;

    public:
        EncodingTable()
            : valid_(false),
              entryCount_(0)
        {
        }
    };
}
