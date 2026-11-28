
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bfa_client_builder
{
namespace tests
{
    struct PeFixtureOptions
    {
        uint16_t machine;
        uint16_t optionalHeaderMagic;
        uint16_t sectionCount;
        uint32_t timestamp;
        uint64_t imageBase;
        uint32_t imageSize;
        uint32_t sectionRawOffset;
        uint32_t sectionRawSize;
    };

    PeFixtureOptions validPe64Options();

    std::vector<uint8_t> makePeFixture(const PeFixtureOptions& options);
    std::vector<uint8_t> makeBfa35662Fixture();

    void writeU16(std::vector<uint8_t>& data, size_t offset, uint16_t value);
    void writeU32(std::vector<uint8_t>& data, size_t offset, uint32_t value);
    void writeU64(std::vector<uint8_t>& data, size_t offset, uint64_t value);
}
}
