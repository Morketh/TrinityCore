
#include "pe_fixture.hpp"

#include <limits>
#include <stdexcept>

namespace bfa_client_builder
{
namespace tests
{
    namespace
    {
        const size_t PeOffset = 0x80;
        const size_t CoffHeaderOffset = PeOffset + 4;
        const size_t OptionalHeaderOffset = CoffHeaderOffset + 20;
        const size_t OptionalHeaderSize = 0xF0;
        const size_t SectionTableOffset = OptionalHeaderOffset + OptionalHeaderSize;
        const size_t SectionHeaderSize = 40;

        const uint32_t SectionAlignment = 0x1000;
        const uint32_t FileAlignment = 0x200;
        const uint32_t DefaultRawOffset = 0x400;
        const uint32_t DefaultRawSize = 0x200;
        const uint32_t DefaultVirtualSize = 0x1000;

        const uint16_t MaximumSectionCount = 96;

        uint32_t alignUp(uint32_t value, uint32_t alignment)
        {
            if (alignment == 0)
                throw std::invalid_argument("Alignment must be nonzero");

            const uint32_t remainder = value % alignment;

            if (remainder == 0)
                return value;

            const uint32_t adjustment = alignment - remainder;

            if (value > std::numeric_limits<uint32_t>::max() - adjustment)
                throw std::invalid_argument("Alignment overflow");

            return value + adjustment;
        }

        size_t checkedAdd(size_t left, size_t right)
        {
            if (left > std::numeric_limits<size_t>::max() - right)
                throw std::invalid_argument("Fixture size overflow");

            return left + right;
        }

        uint32_t checkedMultiply(uint32_t left, uint32_t right)
        {
            if (right != 0 &&
                left > std::numeric_limits<uint32_t>::max() / right)
            {
                throw std::invalid_argument("Fixture section layout overflow");
            }

            return left * right;
        }
    }

    void writeU16(std::vector<uint8_t>& data, size_t offset, uint16_t value)
    {
        if (offset > data.size() || data.size() - offset < 2)
            throw std::out_of_range("writeU16");

        data[offset] = static_cast<uint8_t>(value & 0xFF);
        data[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    }

    void writeU32(std::vector<uint8_t>& data, size_t offset, uint32_t value)
    {
        if (offset > data.size() || data.size() - offset < 4)
            throw std::out_of_range("writeU32");

        for (size_t i = 0; i < 4; ++i)
            data[offset + i] = static_cast<uint8_t>((value >> (i * 8)) & 0xFF);
    }

    void writeU64(std::vector<uint8_t>& data, size_t offset, uint64_t value)
    {
        if (offset > data.size() || data.size() - offset < 8)
            throw std::out_of_range("writeU64");

        for (size_t i = 0; i < 8; ++i)
            data[offset + i] = static_cast<uint8_t>((value >> (i * 8)) & 0xFF);
    }

    PeFixtureOptions validPe64Options()
    {
        PeFixtureOptions options;
        options.machine = 0x8664;
        options.optionalHeaderMagic = 0x20B;
        options.sectionCount = 1;
        options.timestamp = 1598309257;
        options.imageBase = 0x140000000ULL;
        options.imageSize = 0x2000;
        options.sectionRawOffset = DefaultRawOffset;
        options.sectionRawSize = DefaultRawSize;
        return options;
    }


    std::vector<uint8_t> makeBfa35662Fixture()
    {
        const size_t peOffset = 0x168;
        const size_t coffOffset = peOffset + 4;
        const size_t optionalOffset = coffOffset + 20;
        const size_t sectionTableOffset = 0x270;
        const size_t sectionHeaderSize = 40;

        struct Section
        {
            const char* name;
            uint32_t virtualSize;
            uint32_t virtualAddress;
            uint32_t rawSize;
            uint32_t rawOffset;
            uint32_t characteristics;
        };

        const Section sections[] =
        {
            {".text",   0x2116894, 0x01000, 0x2116A00, 0x0000400, 0x60000020},
            {".rdata",  0x04C6DD0, 0x2118000, 0x04C6E00, 0x2116E00, 0x40000040},
            {".data",   0x0668B80, 0x25DF000, 0x02F5800, 0x25DDC00, 0xC0000040},
            {".pdata",  0x021B3A0, 0x2C48000, 0x021B400, 0x28D3400, 0x40000040},
            {"_RDATA",  0x0009B30, 0x2E64000, 0x0009C00, 0x2AEE800, 0x40000040},
            {".rodata", 0x0000330, 0x2E6E000, 0x00000400, 0x2AF8400, 0x40000040},
            {".rsrc",   0x0054A08, 0x2E6F000, 0x0054C00, 0x2AF8800, 0x40000040},
            {".reloc",  0x00396A0, 0x2EC4000, 0x0039800, 0x2B4D400, 0x42000040}
        };

        const uint32_t finalRawEnd =
            sections[7].rawOffset + sections[7].rawSize;

        std::vector<uint8_t> data(finalRawEnd, 0);

        data[0] = 'M';
        data[1] = 'Z';
        writeU32(data, 0x3C, static_cast<uint32_t>(peOffset));

        data[peOffset] = 'P';
        data[peOffset + 1] = 'E';

        writeU16(data, coffOffset, 0x8664);
        writeU16(data, coffOffset + 2, 8);
        writeU32(data, coffOffset + 4, 1598309257);
        writeU16(data, coffOffset + 16, 0xF0);
        writeU16(data, coffOffset + 18, 0x0022);

        writeU16(data, optionalOffset, 0x020B);
        writeU32(data, optionalOffset + 16, 0x1000);
        writeU32(data, optionalOffset + 20, 0x1000);
        writeU64(data, optionalOffset + 24, 0x140000000ULL);
        writeU32(data, optionalOffset + 32, 0x1000);
        writeU32(data, optionalOffset + 36, 0x200);
        writeU32(data, optionalOffset + 56, 0x2EFE000);
        writeU32(data, optionalOffset + 60, 0x400);
        writeU16(data, optionalOffset + 68, 3);
        writeU32(data, optionalOffset + 108, 16);

        for (size_t i = 0; i < 8; ++i)
        {
            const size_t offset =
                sectionTableOffset + i * sectionHeaderSize;

            for (size_t j = 0; j < 8 && sections[i].name[j] != '\0'; ++j)
                data[offset + j] = static_cast<uint8_t>(sections[i].name[j]);

            writeU32(data, offset + 8, sections[i].virtualSize);
            writeU32(data, offset + 12, sections[i].virtualAddress);
            writeU32(data, offset + 16, sections[i].rawSize);
            writeU32(data, offset + 20, sections[i].rawOffset);
            writeU32(data, offset + 36, sections[i].characteristics);
        }

        return data;
    }

    std::vector<uint8_t> makePeFixture(const PeFixtureOptions& options)
    {
        if (options.sectionCount == 0)
            throw std::invalid_argument("Fixture requires at least one section");

        if (options.sectionCount > MaximumSectionCount)
            throw std::invalid_argument("Fixture section count exceeds test limit");

        if (options.optionalHeaderMagic != 0x20B)
            throw std::invalid_argument("Fixture generator currently supports PE32+ only");

        if (options.sectionRawOffset < DefaultRawOffset)
            throw std::invalid_argument("Section raw data overlaps PE headers");

        if (options.sectionRawOffset % FileAlignment != 0)
            throw std::invalid_argument("Section raw offset must be file-aligned");

        if (options.sectionRawSize == 0)
            throw std::invalid_argument("Fixture section raw size must be nonzero");

        if (options.sectionRawSize % FileAlignment != 0)
            throw std::invalid_argument("Section raw size must be file-aligned");

        const size_t sectionTableSize =
            static_cast<size_t>(options.sectionCount) * SectionHeaderSize;

        const size_t sectionTableEnd =
            checkedAdd(SectionTableOffset, sectionTableSize);

        if (sectionTableEnd > options.sectionRawOffset)
            throw std::invalid_argument("Section table overlaps raw data");

        const uint32_t totalRawSize =
            checkedMultiply(options.sectionRawSize, options.sectionCount);

        if (options.sectionRawOffset >
            std::numeric_limits<uint32_t>::max() - totalRawSize)
        {
            throw std::invalid_argument("Fixture raw data exceeds PE addressable range");
        }

        const uint32_t finalRawEnd =
            options.sectionRawOffset + totalRawSize;

        const size_t fileSize = static_cast<size_t>(finalRawEnd);

        const uint32_t finalVirtualEnd =
            checkedAdd(0x1000,
                checkedMultiply(options.sectionCount, SectionAlignment));

        const uint32_t requiredImageSize =
            alignUp(finalVirtualEnd, SectionAlignment);

        if (options.imageSize < requiredImageSize)
            throw std::invalid_argument("Image size does not cover generated sections");

        if (options.imageSize % SectionAlignment != 0)
            throw std::invalid_argument("Image size must be section-aligned");

        std::vector<uint8_t> data(fileSize, 0);

        // DOS header.
        data[0] = 'M';
        data[1] = 'Z';
        writeU32(data, 0x3C, static_cast<uint32_t>(PeOffset));

        // PE signature.
        data[PeOffset] = 'P';
        data[PeOffset + 1] = 'E';
        data[PeOffset + 2] = 0;
        data[PeOffset + 3] = 0;

        // COFF header.
        writeU16(data, CoffHeaderOffset, options.machine);
        writeU16(data, CoffHeaderOffset + 2, options.sectionCount);
        writeU32(data, CoffHeaderOffset + 4, options.timestamp);
        writeU16(data, CoffHeaderOffset + 16,
            static_cast<uint16_t>(OptionalHeaderSize));
        writeU16(data, CoffHeaderOffset + 18, 0x0022);

        // PE32+ optional header.
        writeU16(data, OptionalHeaderOffset, options.optionalHeaderMagic);
        writeU32(data, OptionalHeaderOffset + 16, 0x1000);
        writeU32(data, OptionalHeaderOffset + 20, 0x1000);
        writeU64(data, OptionalHeaderOffset + 24, options.imageBase);
        writeU32(data, OptionalHeaderOffset + 32, SectionAlignment);
        writeU32(data, OptionalHeaderOffset + 36, FileAlignment);
        writeU32(data, OptionalHeaderOffset + 56, options.imageSize);
        writeU32(data, OptionalHeaderOffset + 60,
            static_cast<uint32_t>(options.sectionRawOffset));
        writeU16(data, OptionalHeaderOffset + 68, 3);
        writeU32(data, OptionalHeaderOffset + 108, 16);

        // Section table and raw section data.
        for (uint16_t i = 0; i < options.sectionCount; ++i)
        {
            const size_t offset =
                SectionTableOffset + (static_cast<size_t>(i) * SectionHeaderSize);

            const uint32_t rawOffset =
                options.sectionRawOffset +
                (static_cast<uint32_t>(i) * options.sectionRawSize);

            const uint32_t virtualAddress =
                0x1000 + (static_cast<uint32_t>(i) * SectionAlignment);

            data[offset] = '.';
            data[offset + 1] = 't';
            data[offset + 2] = 'e';
            data[offset + 3] = 's';
            data[offset + 4] = 't';

            writeU32(data, offset + 8, DefaultVirtualSize);
            writeU32(data, offset + 12, virtualAddress);
            writeU32(data, offset + 16, options.sectionRawSize);
            writeU32(data, offset + 20, rawOffset);
            writeU32(data, offset + 36, 0x60000020);
        }

        return data;
    }
}
}
