
#include "pe_image.hpp"

#include <limits>

namespace bfa_client_builder
{
    namespace
    {
        const size_t DosHeaderSize = 64;
        const size_t PeSignatureSize = 4;
        const size_t CoffHeaderSize = 20;
        const size_t Pe32PlusMinimumOptionalHeaderSize = 64;
        const size_t SectionHeaderSize = 40;

        const uint16_t MachineAmd64 = 0x8664;
        const uint16_t Pe32PlusMagic = 0x20B;
        const uint16_t MaximumSectionCount = 96;

        bool rangeAvailable(size_t totalSize, size_t offset, size_t length)
        {
            if (offset > totalSize)
                return false;

            return length <= totalSize - offset;
        }

        uint16_t readU16(const std::vector<uint8_t>& data, size_t offset)
        {
            return static_cast<uint16_t>(data[offset]) |
                (static_cast<uint16_t>(data[offset + 1]) << 8);
        }

        uint32_t readU32(const std::vector<uint8_t>& data, size_t offset)
        {
            uint32_t value = 0;

            for (size_t i = 0; i < 4; ++i)
            {
                value |=
                    static_cast<uint32_t>(data[offset + i]) << (i * 8);
            }

            return value;
        }

        uint64_t readU64(const std::vector<uint8_t>& data, size_t offset)
        {
            uint64_t value = 0;

            for (size_t i = 0; i < 8; ++i)
            {
                value |=
                    static_cast<uint64_t>(data[offset + i]) << (i * 8);
            }

            return value;
        }

        std::string readSectionName(
            const std::vector<uint8_t>& data,
            size_t offset)
        {
            std::string name;

            for (size_t i = 0; i < 8; ++i)
            {
                const char character =
                    static_cast<char>(data[offset + i]);

                if (character == '\0')
                    break;

                name.push_back(character);
            }

            return name;
        }

        bool isPowerOfTwo(uint32_t value)
        {
            return value != 0 && (value & (value - 1)) == 0;
        }

        bool fail(PeParseError reason, PeParseError& error)
        {
            error = reason;
            return false;
        }
    }

    PeImage::PeImage()
        : machine(0),
          sectionCount(0),
          timestamp(0),
          optionalHeaderMagic(0),
          imageBase(0),
          sectionAlignment(0),
          fileAlignment(0),
          imageSize(0),
          headersSize(0),
          peOffset(0)
    {
    }

    bool parsePeImage(
        const std::vector<uint8_t>& data,
        PeImage& image,
        PeParseError& error)
    {
        image = PeImage();
        error = PeParseError::None;

        // DOS header.
        if (data.size() < DosHeaderSize)
            return fail(PeParseError::TruncatedDosHeader, error);

        if (data[0] != 'M' || data[1] != 'Z')
            return fail(PeParseError::InvalidDosSignature, error);

        const uint32_t peOffsetValue = readU32(data, 0x3C);
        const size_t peOffset = static_cast<size_t>(peOffsetValue);

        if (peOffset < DosHeaderSize || peOffset > data.size())
            return fail(PeParseError::InvalidPeOffset, error);

        if (!rangeAvailable(data.size(), peOffset, PeSignatureSize))
            return fail(PeParseError::TruncatedPeSignature, error);

        // PE signature.
        if (data[peOffset] != 'P' ||
            data[peOffset + 1] != 'E' ||
            data[peOffset + 2] != 0 ||
            data[peOffset + 3] != 0)
        {
            return fail(PeParseError::InvalidPeSignature, error);
        }

        // COFF header.
        const size_t coffOffset = peOffset + PeSignatureSize;

        if (!rangeAvailable(data.size(), coffOffset, CoffHeaderSize))
            return fail(PeParseError::TruncatedCoffHeader, error);

        const uint16_t machine = readU16(data, coffOffset);
        const uint16_t sectionCount = readU16(data, coffOffset + 2);
        const uint32_t timestamp = readU32(data, coffOffset + 4);
        const uint16_t optionalHeaderSize =
            readU16(data, coffOffset + 16);

        if (machine != MachineAmd64)
            return fail(PeParseError::UnsupportedMachine, error);

        if (sectionCount == 0 || sectionCount > MaximumSectionCount)
            return fail(PeParseError::InvalidSectionCount, error);

        // Optional header.
        const size_t optionalOffset = coffOffset + CoffHeaderSize;

        if (!rangeAvailable(
                data.size(),
                optionalOffset,
                static_cast<size_t>(optionalHeaderSize)))
        {
            return fail(PeParseError::TruncatedOptionalHeader, error);
        }

        if (optionalHeaderSize < Pe32PlusMinimumOptionalHeaderSize)
            return fail(PeParseError::InvalidOptionalHeaderSize, error);

        const uint16_t optionalMagic =
            readU16(data, optionalOffset);

        if (optionalMagic != Pe32PlusMagic)
            return fail(PeParseError::UnsupportedOptionalHeader, error);

        // PE32+ fields used by this parser.
        const uint64_t imageBase =
            readU64(data, optionalOffset + 24);

        const uint32_t sectionAlignment =
            readU32(data, optionalOffset + 32);

        const uint32_t fileAlignment =
            readU32(data, optionalOffset + 36);

        const uint32_t imageSize =
            readU32(data, optionalOffset + 56);

        const uint32_t headersSize =
            readU32(data, optionalOffset + 60);

        if (sectionAlignment == 0 ||
            fileAlignment == 0 ||
            imageSize == 0 ||
            headersSize == 0)
        {
            return fail(PeParseError::InvalidImageMetadata, error);
        }

        if (!isPowerOfTwo(fileAlignment) || fileAlignment > 0x10000)
            return fail(PeParseError::InvalidFileAlignment, error);

        if (!isPowerOfTwo(sectionAlignment))
            return fail(PeParseError::InvalidSectionAlignment, error);

        if (sectionAlignment < 0x1000)
        {
            if (fileAlignment != sectionAlignment)
                return fail(PeParseError::InvalidFileAlignment, error);
        }
        else
        {
            if (fileAlignment < 0x200 || sectionAlignment < fileAlignment)
                return fail(PeParseError::InvalidFileAlignment, error);
        }

        if (headersSize % fileAlignment != 0)
            return fail(PeParseError::MisalignedHeadersSize, error);

        if (imageSize % sectionAlignment != 0)
            return fail(PeParseError::MisalignedImageSize, error);

        // Section table.
        const size_t sectionTableOffset =
            optionalOffset + static_cast<size_t>(optionalHeaderSize);

        const size_t sectionTableSize =
            static_cast<size_t>(sectionCount) * SectionHeaderSize;

        if (!rangeAvailable(
                data.size(),
                sectionTableOffset,
                sectionTableSize))
        {
            return fail(PeParseError::TruncatedSectionTable, error);
        }

        const size_t sectionTableEnd =
            sectionTableOffset + sectionTableSize;

        if (headersSize > data.size() ||
            headersSize < sectionTableEnd)
        {
            return fail(PeParseError::InvalidHeadersSize, error);
        }

        std::vector<PeSection> sections;
        sections.reserve(sectionCount);

        for (uint16_t i = 0; i < sectionCount; ++i)
        {
            const size_t offset =
                sectionTableOffset +
                (static_cast<size_t>(i) * SectionHeaderSize);

            PeSection section;
            section.name = readSectionName(data, offset);
            section.virtualSize = readU32(data, offset + 8);
            section.virtualAddress = readU32(data, offset + 12);
            section.rawSize = readU32(data, offset + 16);
            section.rawOffset = readU32(data, offset + 20);
            section.characteristics = readU32(data, offset + 36);

            if (section.virtualAddress % sectionAlignment != 0)
                return fail(PeParseError::MisalignedSectionVirtualAddress, error);

            const uint64_t virtualExtent =
                section.virtualSize > section.rawSize
                    ? section.virtualSize
                    : section.rawSize;

            const uint64_t virtualEnd =
                static_cast<uint64_t>(section.virtualAddress) + virtualExtent;

            if (virtualEnd > imageSize)
                return fail(PeParseError::SectionVirtualRangeOutOfBounds, error);

            if (virtualExtent != 0)
            {
                const uint64_t virtualStart = section.virtualAddress;

                for (std::vector<PeSection>::const_iterator previous = sections.begin();
                     previous != sections.end(); ++previous)
                {
                    uint64_t previousVirtualExtent = previous->virtualSize;

                    if (previous->rawSize > previousVirtualExtent)
                        previousVirtualExtent = previous->rawSize;

                    if (previousVirtualExtent == 0)
                        continue;

                    const uint64_t previousStart = previous->virtualAddress;
                    const uint64_t previousEnd =
                        previousStart + previousVirtualExtent;

                    if (virtualStart < previousEnd &&
                        previousStart < virtualEnd)
                    {
                        return fail(
                            PeParseError::OverlappingSectionVirtualData,
                            error);
                    }
                }
            }

            if (section.rawSize != 0)
            {
                const uint64_t rawOffset = section.rawOffset;
                const uint64_t rawSize = section.rawSize;
                const uint64_t rawEnd = rawOffset + rawSize;

                if (rawOffset < headersSize)
                {
                    return fail(
                        PeParseError::SectionRawDataBeforeHeaders,
                        error);
                }

                if (section.rawOffset % fileAlignment != 0)
                    return fail(PeParseError::MisalignedSectionRawOffset, error);

                if (section.rawSize % fileAlignment != 0)
                    return fail(PeParseError::MisalignedSectionRawSize, error);

                if (!rangeAvailable(data.size(),
                        static_cast<size_t>(rawOffset),
                        static_cast<size_t>(rawSize)))
                {
                    return fail(
                        PeParseError::SectionRawDataOutOfBounds,
                        error);
                }

                if (sectionAlignment < 0x1000 &&
                    section.rawOffset != section.virtualAddress)
                {
                    return fail(PeParseError::MisalignedSectionRawOffset, error);
                }

                for (std::vector<PeSection>::const_iterator previous = sections.begin();
                     previous != sections.end(); ++previous)
                {
                    if (previous->rawSize == 0)
                        continue;

                    const uint64_t previousStart = previous->rawOffset;
                    const uint64_t previousEnd = previousStart + previous->rawSize;

                    if (rawOffset < previousEnd && previousStart < rawEnd)
                        return fail(PeParseError::OverlappingSectionRawData, error);
                }
            }

            sections.push_back(section);
        }

        image.machine = machine;
        image.sectionCount = sectionCount;
        image.timestamp = timestamp;
        image.optionalHeaderMagic = optionalMagic;
        image.imageBase = imageBase;
        image.sectionAlignment = sectionAlignment;
        image.fileAlignment = fileAlignment;
        image.imageSize = imageSize;
        image.headersSize = headersSize;
        image.peOffset = peOffsetValue;
        image.sections.swap(sections);

        return true;
    }

    bool rvaToFileOffset(
        const PeImage& image,
        uint32_t rva,
        size_t& fileOffset)
    {
        return rvaRangeToFileOffset(image, rva, 1, fileOffset);
    }

    bool rvaRangeToFileOffset(
        const PeImage& image,
        uint32_t rva,
        size_t length,
        size_t& fileOffset)
    {
        fileOffset = 0;

        if (length == 0)
            return false;

        const uint64_t rvaStart = rva;
        const uint64_t rangeLength = static_cast<uint64_t>(length);

        if (rangeLength > std::numeric_limits<uint64_t>::max() - rvaStart)
            return false;

        const uint64_t rvaEnd = rvaStart + rangeLength;

        if (rvaEnd > image.imageSize)
            return false;

        // Header ranges must remain entirely inside the headers.
        if (rvaStart < image.headersSize)
        {
            if (rvaEnd > image.headersSize)
                return false;

            fileOffset = static_cast<size_t>(rva);
            return true;
        }

        // Section ranges must remain entirely inside one raw-backed range.
        for (std::vector<PeSection>::const_iterator section = image.sections.begin();
             section != image.sections.end(); ++section)
        {
            if (rvaStart < section->virtualAddress)
                continue;

            const uint64_t delta =
                rvaStart - static_cast<uint64_t>(section->virtualAddress);

            if (delta >= section->rawSize)
                continue;

            if (rangeLength > static_cast<uint64_t>(section->rawSize) - delta)
                return false;

            const uint64_t mappedOffset =
                static_cast<uint64_t>(section->rawOffset) + delta;

            if (mappedOffset > std::numeric_limits<size_t>::max())
                return false;

            fileOffset = static_cast<size_t>(mappedOffset);
            return true;
        }

        return false;
    }

    const char* peParseErrorMessage(PeParseError error)
    {
        switch (error)
        {
            case PeParseError::None:
                return "No error";

            case PeParseError::TruncatedDosHeader:
                return "DOS header is truncated";

            case PeParseError::InvalidDosSignature:
                return "Invalid DOS signature";

            case PeParseError::InvalidPeOffset:
                return "Invalid PE header offset";

            case PeParseError::TruncatedPeSignature:
                return "PE signature is truncated";

            case PeParseError::InvalidPeSignature:
                return "Invalid PE signature";

            case PeParseError::TruncatedCoffHeader:
                return "COFF header is truncated";

            case PeParseError::UnsupportedMachine:
                return "Unsupported PE machine architecture";

            case PeParseError::InvalidSectionCount:
                return "Invalid PE section count";

            case PeParseError::TruncatedOptionalHeader:
                return "Optional header is truncated";

            case PeParseError::UnsupportedOptionalHeader:
                return "Unsupported optional header format";

            case PeParseError::InvalidOptionalHeaderSize:
                return "Optional header is too small";

            case PeParseError::InvalidImageMetadata:
                return "Invalid PE image metadata";

            case PeParseError::InvalidFileAlignment:
                return "Invalid PE file alignment";

            case PeParseError::InvalidSectionAlignment:
                return "Invalid PE section alignment";

            case PeParseError::MisalignedHeadersSize:
                return "PE headers size is not file-aligned";

            case PeParseError::MisalignedImageSize:
                return "PE image size is not section-aligned";

            case PeParseError::MisalignedSectionRawOffset:
                return "Section raw offset is misaligned";

            case PeParseError::MisalignedSectionRawSize:
                return "Section raw size is misaligned";

            case PeParseError::MisalignedSectionVirtualAddress:
                return "Section virtual address is misaligned";

            case PeParseError::SectionVirtualRangeOutOfBounds:
                return "Section virtual range extends beyond the image";

            case PeParseError::OverlappingSectionRawData:
                return "Section raw data ranges overlap";

            case PeParseError::OverlappingSectionVirtualData:
                return "Section virtual address ranges overlap";

            case PeParseError::TruncatedSectionTable:
                return "Section table is truncated";

            case PeParseError::InvalidHeadersSize:
                return "Invalid PE headers size";

            case PeParseError::SectionRawDataBeforeHeaders:
                return "Section raw data overlaps PE headers";

            case PeParseError::SectionRawDataOutOfBounds:
                return "Section raw data extends beyond the file";
        }

        return "Unknown PE parsing error";
    }
}
