
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    enum class PeParseError
    {
        None,
        TruncatedDosHeader,
        InvalidDosSignature,
        InvalidPeOffset,
        TruncatedPeSignature,
        InvalidPeSignature,
        TruncatedCoffHeader,
        UnsupportedMachine,
        InvalidSectionCount,
        TruncatedOptionalHeader,
        UnsupportedOptionalHeader,
        InvalidOptionalHeaderSize,
        InvalidImageMetadata,
        InvalidFileAlignment,
        InvalidSectionAlignment,
        MisalignedHeadersSize,
        MisalignedImageSize,
        MisalignedSectionRawOffset,
        MisalignedSectionRawSize,
        MisalignedSectionVirtualAddress,
        SectionVirtualRangeOutOfBounds,
        OverlappingSectionRawData,
        OverlappingSectionVirtualData,
        TruncatedSectionTable,
        InvalidHeadersSize,
        SectionRawDataBeforeHeaders,
        SectionRawDataOutOfBounds
    };

    struct PeSection
    {
        std::string name;
        uint32_t virtualSize;
        uint32_t virtualAddress;
        uint32_t rawSize;
        uint32_t rawOffset;
        uint32_t characteristics;
    };

    struct PeImage
    {
        uint16_t machine;
        uint16_t sectionCount;
        uint32_t timestamp;
        uint16_t optionalHeaderMagic;
        uint64_t imageBase;
        uint32_t sectionAlignment;
        uint32_t fileAlignment;
        uint32_t imageSize;
        uint32_t headersSize;
        uint32_t peOffset;
        std::vector<PeSection> sections;

        PeImage();
    };

    bool parsePeImage(
        const std::vector<uint8_t>& data,
        PeImage& image,
        PeParseError& error);

    bool rvaToFileOffset(
        const PeImage& image,
        uint32_t rva,
        size_t& fileOffset);

    bool rvaRangeToFileOffset(
        const PeImage& image,
        uint32_t rva,
        size_t length,
        size_t& fileOffset);

    const char* peParseErrorMessage(PeParseError error);
}
