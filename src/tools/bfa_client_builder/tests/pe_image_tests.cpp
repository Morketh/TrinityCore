#include "../pe_image.hpp"
#include "../patch_target.hpp"
#include "../patch_apply.hpp"
#include "../patch_plan.hpp"
#include "pe_fixture.hpp"

#include <iostream>
#include <limits>
#include <vector>

namespace
{
    using bfa_client_builder::PeImage;
    using bfa_client_builder::PeParseError;
    using bfa_client_builder::parsePeImage;
    using bfa_client_builder::rvaToFileOffset;
    using bfa_client_builder::rvaRangeToFileOffset;
    using bfa_client_builder::tests::PeFixtureOptions;
    using bfa_client_builder::tests::makePeFixture;
    using bfa_client_builder::tests::makeBfa35662Fixture;
    using bfa_client_builder::tests::validPe64Options;
    using bfa_client_builder::tests::writeU16;
    using bfa_client_builder::tests::writeU32;

    const size_t CoffOffset = 0x84;
    const size_t OptionalOffset = 0x98;
    const size_t SectionTableOffset = 0x188;
    const size_t SectionHeaderSize = 40;

    const size_t FileAlignmentOffset = OptionalOffset + 36;
    const size_t SectionAlignmentOffset = OptionalOffset + 32;
    const size_t ImageSizeOffset = OptionalOffset + 56;
    const size_t HeadersSizeOffset = OptionalOffset + 60;

    const size_t FirstSectionOffset = SectionTableOffset;
    const size_t SecondSectionOffset = SectionTableOffset + SectionHeaderSize;

    const size_t SectionVirtualSizeOffset = 8;
    const size_t SectionVirtualAddressOffset = 12;
    const size_t SectionRawSizeOffset = 16;
    const size_t SectionRawOffsetOffset = 20;

    std::vector<uint8_t> makeFixture(uint16_t sectionCount, uint32_t imageSize)
    {
        PeFixtureOptions options = validPe64Options();
        options.sectionCount = sectionCount;
        options.imageSize = imageSize;
        return makePeFixture(options);
    }

    bool expectSuccess(const std::vector<uint8_t>& data)
    {
        PeImage image;
        PeParseError error = PeParseError::None;

        const bool parsed = parsePeImage(data, image, error);

        if (!parsed)
        {
            std::cerr << "  Expected success, got: "
                      << bfa_client_builder::peParseErrorMessage(error)
                      << '\n';
            return false;
        }

        if (error != PeParseError::None)
        {
            std::cerr << "  Parser returned success with a non-empty error\n";
            return false;
        }

        return true;
    }

    bool expectFailure(
        const std::vector<uint8_t>& data,
        PeParseError expected)
    {
        PeImage image;
        PeParseError actual = PeParseError::None;

        const bool parsed = parsePeImage(data, image, actual);

        if (parsed)
        {
            std::cerr << "  Expected failure: "
                      << bfa_client_builder::peParseErrorMessage(expected)
                      << ", but parsing succeeded\n";
            return false;
        }

        if (actual != expected)
        {
            std::cerr << "  Expected: "
                      << bfa_client_builder::peParseErrorMessage(expected)
                      << "\n  Actual:   "
                      << bfa_client_builder::peParseErrorMessage(actual)
                      << '\n';
            return false;
        }

        return true;
    }

    bool testValidOneSection()
    {
        return expectSuccess(makeFixture(1, 0x2000));
    }

    bool testValidEightSections()
    {
        return expectSuccess(makeFixture(8, 0x9000));
    }

    bool testTruncatedDosHeader()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        data.resize(20);
        return expectFailure(data, PeParseError::TruncatedDosHeader);
    }

    bool testInvalidDosSignature()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        data[0] = 'X';
        return expectFailure(data, PeParseError::InvalidDosSignature);
    }

    bool testInvalidPeOffset()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, 0x3C, 0xFFFFFFFF);
        return expectFailure(data, PeParseError::InvalidPeOffset);
    }

    bool testTruncatedPeSignature()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, 0x3C, static_cast<uint32_t>(data.size() - 2));
        return expectFailure(data, PeParseError::TruncatedPeSignature);
    }

    bool testInvalidPeSignature()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        data[0x80] = 'X';
        return expectFailure(data, PeParseError::InvalidPeSignature);
    }

    bool testTruncatedCoffHeader()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        data.resize(CoffOffset + 10);
        return expectFailure(data, PeParseError::TruncatedCoffHeader);
    }

    bool testUnsupportedMachine()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU16(data, CoffOffset, 0x014C);
        return expectFailure(data, PeParseError::UnsupportedMachine);
    }

    bool testZeroSectionCount()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU16(data, CoffOffset + 2, 0);
        return expectFailure(data, PeParseError::InvalidSectionCount);
    }

    bool testExcessiveSectionCount()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU16(data, CoffOffset + 2, 97);
        return expectFailure(data, PeParseError::InvalidSectionCount);
    }

    bool testTruncatedOptionalHeader()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        data.resize(OptionalOffset + 32);
        return expectFailure(data, PeParseError::TruncatedOptionalHeader);
    }

    bool testOptionalHeaderTooSmall()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU16(data, CoffOffset + 16, 63);
        return expectFailure(data, PeParseError::InvalidOptionalHeaderSize);
    }

    bool testUnsupportedOptionalHeader()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU16(data, OptionalOffset, 0x010B);
        return expectFailure(data, PeParseError::UnsupportedOptionalHeader);
    }

    bool testZeroSectionAlignment()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, SectionAlignmentOffset, 0);
        return expectFailure(data, PeParseError::InvalidImageMetadata);
    }

    bool testNonPowerOfTwoFileAlignment()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, FileAlignmentOffset, 0x300);
        return expectFailure(data, PeParseError::InvalidFileAlignment);
    }

    bool testNonPowerOfTwoSectionAlignment()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, SectionAlignmentOffset, 0x1800);
        return expectFailure(data, PeParseError::InvalidSectionAlignment);
    }

    bool testMisalignedHeadersSize()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, HeadersSizeOffset, 0x401);
        return expectFailure(data, PeParseError::MisalignedHeadersSize);
    }

    bool testMisalignedImageSize()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, ImageSizeOffset, 0x2001);
        return expectFailure(data, PeParseError::MisalignedImageSize);
    }

    bool testMisalignedSectionRawOffset()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(
            data,
            FirstSectionOffset + SectionRawOffsetOffset,
            0x401);
        return expectFailure(data, PeParseError::MisalignedSectionRawOffset);
    }

    bool testMisalignedSectionRawSize()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(
            data,
            FirstSectionOffset + SectionRawSizeOffset,
            0x201);
        return expectFailure(data, PeParseError::MisalignedSectionRawSize);
    }

    bool testMisalignedSectionVirtualAddress()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(
            data,
            FirstSectionOffset + SectionVirtualAddressOffset,
            0x1001);
        return expectFailure(
            data,
            PeParseError::MisalignedSectionVirtualAddress);
    }

    bool testSectionVirtualRangeOutOfBounds()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, ImageSizeOffset, 0x1000);
        return expectFailure(
            data,
            PeParseError::SectionVirtualRangeOutOfBounds);
    }

    bool testTruncatedSectionTable()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU16(data, CoffOffset + 2, 2);
        data.resize(SectionTableOffset + SectionHeaderSize);
        return expectFailure(data, PeParseError::TruncatedSectionTable);
    }

    bool testHeadersSizeSmallerThanSectionTable()
    {
        std::vector<uint8_t> data = makeFixture(4, 0x5000);
        writeU32(data, HeadersSizeOffset, 0x200);
        return expectFailure(data, PeParseError::InvalidHeadersSize);
    }

    bool testSectionRawDataBeforeHeaders()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(
            data,
            FirstSectionOffset + SectionRawOffsetOffset,
            0x200);
        return expectFailure(
            data,
            PeParseError::SectionRawDataBeforeHeaders);
    }

    bool testSectionRawDataOutOfBounds()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(
            data,
            FirstSectionOffset + SectionRawOffsetOffset,
            0x100000);
        return expectFailure(
            data,
            PeParseError::SectionRawDataOutOfBounds);
    }

    bool testOverlappingRawSections()
    {
        std::vector<uint8_t> data = makeFixture(2, 0x3000);
        writeU32(
            data,
            SecondSectionOffset + SectionRawOffsetOffset,
            0x400);
        return expectFailure(data, PeParseError::OverlappingSectionRawData);
    }

    bool testNonOverlappingVirtualSections()
    {
        return expectSuccess(makeFixture(2, 0x3000));
    }

    bool testTouchingVirtualSectionBoundaries()
    {
        std::vector<uint8_t> data = makeFixture(2, 0x3000);
        writeU32(
            data,
            SecondSectionOffset + SectionVirtualAddressOffset,
            0x2000);
        return expectSuccess(data);
    }

    bool testOverlappingVirtualSections()
    {
        std::vector<uint8_t> data = makeFixture(2, 0x3000);
        writeU32(
            data,
            SecondSectionOffset + SectionVirtualAddressOffset,
            0x1000);
        return expectFailure(
            data,
            PeParseError::OverlappingSectionVirtualData);
    }

    bool testZeroRawSizeSection()
    {
        std::vector<uint8_t> data = makeFixture(2, 0x3000);
        writeU32(
            data,
            SecondSectionOffset + SectionRawSizeOffset,
            0);
        return expectSuccess(data);
    }

    bool testZeroRawSizeSectionWithVirtualOverlap()
    {
        std::vector<uint8_t> data = makeFixture(2, 0x3000);
        writeU32(
            data,
            SecondSectionOffset + SectionRawSizeOffset,
            0);
        writeU32(
            data,
            SecondSectionOffset + SectionVirtualAddressOffset,
            0x1000);
        return expectFailure(
            data,
            PeParseError::OverlappingSectionVirtualData);
    }

    bool testZeroVirtualSizeUsesRawExtent()
    {
        std::vector<uint8_t> data = makeFixture(2, 0x3000);
        writeU32(
            data,
            SecondSectionOffset + SectionVirtualSizeOffset,
            0);
        writeU32(
            data,
            SecondSectionOffset + SectionVirtualAddressOffset,
            0x1000);
        return expectFailure(
            data,
            PeParseError::OverlappingSectionVirtualData);
    }

    bool testZeroRawAndVirtualExtent()
    {
        std::vector<uint8_t> data = makeFixture(2, 0x3000);
        writeU32(
            data,
            SecondSectionOffset + SectionRawSizeOffset,
            0);
        writeU32(
            data,
            SecondSectionOffset + SectionVirtualSizeOffset,
            0);
        return expectSuccess(data);
    }

    bool testLowAlignmentPe()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);

        writeU32(data, SectionAlignmentOffset, 0x200);
        writeU32(data, FileAlignmentOffset, 0x200);
        writeU32(data, ImageSizeOffset, 0x1400);
        writeU32(
            data,
            FirstSectionOffset + SectionVirtualAddressOffset,
            0x400);

        return expectSuccess(data);
    }

    bool testZeroFileAlignment()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, FileAlignmentOffset, 0);
        return expectFailure(data, PeParseError::InvalidImageMetadata);
    }

    bool testZeroImageSize()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, ImageSizeOffset, 0);
        return expectFailure(data, PeParseError::InvalidImageMetadata);
    }

    bool testZeroHeadersSize()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, HeadersSizeOffset, 0);
        return expectFailure(data, PeParseError::InvalidImageMetadata);
    }

    bool testFileAlignmentAboveMaximum()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, FileAlignmentOffset, 0x20000);
        return expectFailure(data, PeParseError::InvalidFileAlignment);
    }

    bool testInvalidLowAlignmentCombination()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, SectionAlignmentOffset, 0x200);
        writeU32(data, FileAlignmentOffset, 0x100);
        return expectFailure(data, PeParseError::InvalidFileAlignment);
    }

    bool testLowAlignmentRawOffsetMismatch()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);

        writeU32(data, SectionAlignmentOffset, 0x200);
        writeU32(data, FileAlignmentOffset, 0x200);
        writeU32(data, ImageSizeOffset, 0x1600);
        writeU32(
            data,
            FirstSectionOffset + SectionVirtualAddressOffset,
            0x600);

        return expectFailure(
            data,
            PeParseError::MisalignedSectionRawOffset);
    }

    bool testRawSectionRangeExtendsPastEndOfFile()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(
            data,
            FirstSectionOffset + SectionRawSizeOffset,
            0x400);

        return expectFailure(
            data,
            PeParseError::SectionRawDataOutOfBounds);
    }

    bool testHeadersSizeExceedsFileSize()
    {
        std::vector<uint8_t> data = makeFixture(1, 0x2000);
        writeU32(data, HeadersSizeOffset, 0x800);
        return expectFailure(data, PeParseError::InvalidHeadersSize);
    }

    bool testOutputResetAfterFailure()
    {
        std::vector<uint8_t> validData = makeFixture(1, 0x2000);
        std::vector<uint8_t> invalidData = validData;
        invalidData[0] = 'X';

        PeImage image;
        PeParseError error = PeParseError::None;

        if (!parsePeImage(validData, image, error))
            return false;

        if (image.machine == 0 || image.sections.empty())
            return false;

        if (parsePeImage(invalidData, image, error))
            return false;

        if (error != PeParseError::InvalidDosSignature)
            return false;

        if (image.machine != 0 ||
            image.sectionCount != 0 ||
            image.imageBase != 0 ||
            image.imageSize != 0 ||
            image.headersSize != 0 ||
            !image.sections.empty())
        {
            std::cerr << "  Parser did not reset output image after failure\n";
            return false;
        }

        return true;
    }

    bool testPatchTargetValid()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};

        for (size_t i = 0; i < expected.size(); ++i)
            data[0x400 + i] = expected[i];

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (!bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, expected, replacement, offset, error))
            return false;

        return offset == 0x400 &&
            error == bfa_client_builder::PatchTargetError::None &&
            data[0x400] == 0x11 &&
            data[0x401] == 0x22 &&
            data[0x402] == 0x33 &&
            data[0x403] == 0x44;
    }


    bool testPatchTargetContextValid()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};
        const std::vector<uint8_t> context = {0x55, 0x66};

        for (size_t i = 0; i < expected.size(); ++i)
            data[0x400 + i] = expected[i];

        data[0x404] = context[0];
        data[0x405] = context[1];

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (!bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, expected, replacement,
                offset, error, context))
            return false;

        return offset == 0x400 &&
            error == bfa_client_builder::PatchTargetError::None;
    }

    bool testPatchTargetContextMismatch()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};
        const std::vector<uint8_t> context = {0x55};

        for (size_t i = 0; i < expected.size(); ++i)
            data[0x400 + i] = expected[i];

        data[0x404] = 0x99;

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, expected, replacement,
                offset, error, context))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::ContextBytesMismatch;
    }

    bool testPatchTargetContextOutOfBounds()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};
        const std::vector<uint8_t> context = {0x55};

        for (size_t i = 0; i < expected.size(); ++i)
            data[0x400 + i] = expected[i];

        data.resize(0x404);

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, expected, replacement,
                offset, error, context))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::ContextOutOfBounds;
    }

    bool testPatchTargetOriginalBytesMismatch()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        data[0x400] = 0x11;
        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, expected, replacement, offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::OriginalBytesMismatch;
    }

    bool testPatchTargetEmptyExpectedBytes()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> empty;
        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, empty, empty, offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::EmptyExpectedBytes;
    }

    bool testPatchTargetReplacementSizeMismatch()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x00, 0x00};
        const std::vector<uint8_t> replacement = {0xAA};
        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, expected, replacement, offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::ReplacementSizeMismatch;
    }

    bool testPatchTargetUnmappedRva()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x00};
        const std::vector<uint8_t> replacement = {0xAA};
        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::validatePatchTarget(
                data, image, image.imageSize, expected, replacement,
                offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::RvaNotFileBacked;
    }

    bool testPatchTargetFileRangeOutOfBounds()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        data.resize(0x402);

        const std::vector<uint8_t> expected = {0x00, 0x00, 0x00, 0x00};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};
        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::validatePatchTarget(
                data, image, 0x1000, expected, replacement, offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::FileRangeOutOfBounds;
    }

    bool testPatchApplyValid()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};

        for (size_t i = 0; i < expected.size(); ++i)
            data[0x400 + i] = expected[i];

        const std::vector<uint8_t> originalData = data;
        std::vector<uint8_t> expectedData = originalData;

        for (size_t i = 0; i < replacement.size(); ++i)
            expectedData[0x400 + i] = replacement[i];

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (!bfa_client_builder::applyPatchOperation(
                data, image, 0x1000, expected, replacement, offset, error))
            return false;

        return offset == 0x400 &&
            error == bfa_client_builder::PatchTargetError::None &&
            data == expectedData;
    }

    bool testPatchApplyOriginalBytesMismatchLeavesDataUnchanged()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        data[0x400] = 0x11;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};
        const std::vector<uint8_t> originalData = data;

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::applyPatchOperation(
                data, image, 0x1000, expected, replacement, offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::OriginalBytesMismatch &&
            data == originalData;
    }

    bool testPatchApplyUnmappedRvaLeavesDataUnchanged()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x00};
        const std::vector<uint8_t> replacement = {0xAA};
        const std::vector<uint8_t> originalData = data;

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::applyPatchOperation(
                data, image, image.imageSize, expected, replacement, offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::RvaNotFileBacked &&
            data == originalData;
    }

    bool testPatchApplySizeMismatchLeavesDataUnchanged()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x00, 0x00};
        const std::vector<uint8_t> replacement = {0xAA};
        const std::vector<uint8_t> originalData = data;

        size_t offset = 999;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::applyPatchOperation(
                data, image, 0x1000, expected, replacement, offset, error))
            return false;

        return offset == 0 &&
            error == bfa_client_builder::PatchTargetError::ReplacementSizeMismatch &&
            data == originalData;
    }

    bool testPatchApplyCapturesEvidence()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};

        for (size_t i = 0; i < expected.size(); ++i)
            data[0x400 + i] = expected[i];

        bfa_client_builder::AppliedPatch applied;
        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (!bfa_client_builder::applyPatchOperation(
                data, image, 0x1000, expected, replacement, applied, error))
            return false;

        return applied.rva == 0x1000 &&
            applied.fileOffset == 0x400 &&
            applied.originalBytes == expected &&
            applied.replacementBytes == replacement &&
            error == bfa_client_builder::PatchTargetError::None &&
            data[0x400] == 0xAA &&
            data[0x401] == 0xBB &&
            data[0x402] == 0xCC &&
            data[0x403] == 0xDD;
    }

    bool testPatchApplyFailureResetsEvidence()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacement = {0xAA, 0xBB, 0xCC, 0xDD};
        const std::vector<uint8_t> originalData = data;

        bfa_client_builder::AppliedPatch applied;
        applied.rva = 0xDEADBEEF;
        applied.fileOffset = 999;
        applied.originalBytes = {0x11};
        applied.replacementBytes = {0x22};

        bfa_client_builder::PatchTargetError error =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::applyPatchOperation(
                data, image, 0x1000, expected, replacement, applied, error))
            return false;

        return applied.rva == 0 &&
            applied.fileOffset == 0 &&
            applied.originalBytes.empty() &&
            applied.replacementBytes.empty() &&
            error == bfa_client_builder::PatchTargetError::OriginalBytesMismatch &&
            data == originalData;
    }

    bool testPatchCatalogValid()
    {
        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000, {0x11}, {0xAA},
            "patch-primary", "Primary patch"
        });
        operations.push_back({
            0x1010, {0x22}, {0xBB},
            "patch-secondary", "Secondary patch"
        });

        size_t invalidIndex = 999;
        bfa_client_builder::PatchPlanError error =
            bfa_client_builder::PatchPlanError::PatchTargetRejected;

        return bfa_client_builder::validatePatchCatalog(
                   operations, invalidIndex, error) &&
            invalidIndex == static_cast<size_t>(-1) &&
            error == bfa_client_builder::PatchPlanError::None;
    }

    bool testPatchCatalogRejectsEmptyId()
    {
        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000, {0x11}, {0xAA},
            "", "Missing identity"
        });

        size_t invalidIndex = 999;
        bfa_client_builder::PatchPlanError error =
            bfa_client_builder::PatchPlanError::None;

        return !bfa_client_builder::validatePatchCatalog(
                   operations, invalidIndex, error) &&
            invalidIndex == 0 &&
            error == bfa_client_builder::PatchPlanError::EmptyPatchId;
    }

    bool testPatchCatalogRejectsWhitespaceId()
    {
        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000, {0x11}, {0xAA},
            " \t\n ", "Whitespace-only identity"
        });

        size_t invalidIndex = 999;
        bfa_client_builder::PatchPlanError error =
            bfa_client_builder::PatchPlanError::None;

        return !bfa_client_builder::validatePatchCatalog(
                   operations, invalidIndex, error) &&
            invalidIndex == 0 &&
            error == bfa_client_builder::PatchPlanError::EmptyPatchId;
    }

    bool testPatchCatalogRejectsDuplicateIds()
    {
        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000, {0x11}, {0xAA},
            "duplicate-id", "First patch"
        });
        operations.push_back({
            0x1010, {0x22}, {0xBB},
            "duplicate-id", "Second patch"
        });

        size_t invalidIndex = 999;
        bfa_client_builder::PatchPlanError error =
            bfa_client_builder::PatchPlanError::None;

        return !bfa_client_builder::validatePatchCatalog(
                   operations, invalidIndex, error) &&
            invalidIndex == 1 &&
            error == bfa_client_builder::PatchPlanError::DuplicatePatchId;
    }

    bool testPatchPlanRejectsInvalidCatalog()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        data[0x400] = 0x11;
        const std::vector<uint8_t> originalData = data;

        std::vector<bfa_client_builder::PatchOperation> operations;
        operations.push_back({
            0x1000,
            {0x11},
            {0xAA},
            "",
            "Missing identity"
        });

        std::vector<bfa_client_builder::AppliedPatch> applied;
        bfa_client_builder::AppliedPatch staleEvidence;
        staleEvidence.patchId = "stale-evidence";
        applied.push_back(staleEvidence);

        size_t failedIndex = 999;
        bfa_client_builder::PatchPlanError planError =
            bfa_client_builder::PatchPlanError::None;
        bfa_client_builder::PatchTargetError targetError =
            bfa_client_builder::PatchTargetError::None;

        const bool result = bfa_client_builder::applyPatchPlan(
            data, image, operations, applied,
            failedIndex, planError, targetError);

        return !result &&
            data == originalData &&
            applied.empty() &&
            failedIndex == 0 &&
            planError == bfa_client_builder::PatchPlanError::EmptyPatchId &&
            targetError == bfa_client_builder::PatchTargetError::None;
    }

    bool testPatchPlanRejectsDuplicateCatalogIds()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expectedA = {0x11, 0x22};
        const std::vector<uint8_t> expectedB = {0x33, 0x44};
        const std::vector<uint8_t> replacementA = {0xAA, 0xBB};
        const std::vector<uint8_t> replacementB = {0xCC, 0xDD};

        data[0x400] = 0x11;
        data[0x401] = 0x22;
        data[0x410] = 0x33;
        data[0x411] = 0x44;

        const std::vector<uint8_t> originalData = data;

        std::vector<bfa_client_builder::PatchOperation> operations;
        operations.push_back({
            0x1000, expectedA, replacementA,
            "duplicate-id", "First operation"
        });
        operations.push_back({
            0x1010, expectedB, replacementB,
            "duplicate-id", "Second operation"
        });

        std::vector<bfa_client_builder::AppliedPatch> applied;
        size_t failedIndex = 999;
        bfa_client_builder::PatchPlanError planError =
            bfa_client_builder::PatchPlanError::None;
        bfa_client_builder::PatchTargetError targetError =
            bfa_client_builder::PatchTargetError::None;

        const bool result = bfa_client_builder::applyPatchPlan(
            data, image, operations, applied,
            failedIndex, planError, targetError);

        return !result &&
            data == originalData &&
            applied.empty() &&
            failedIndex == 1 &&
            planError == bfa_client_builder::PatchPlanError::DuplicatePatchId &&
            targetError == bfa_client_builder::PatchTargetError::None;
    }

    bool testPatchPlanValid()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expectedA = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> replacementA = {0xAA, 0xBB, 0xCC, 0xDD};
        const std::vector<uint8_t> expectedB = {0x55, 0x66};
        const std::vector<uint8_t> replacementB = {0xEE, 0xFF};

        for (size_t i = 0; i < expectedA.size(); ++i)
            data[0x400 + i] = expectedA[i];

        for (size_t i = 0; i < expectedB.size(); ++i)
            data[0x410 + i] = expectedB[i];

        std::vector<uint8_t> expectedData = data;

        for (size_t i = 0; i < replacementA.size(); ++i)
            expectedData[0x400 + i] = replacementA[i];

        for (size_t i = 0; i < replacementB.size(); ++i)
            expectedData[0x410 + i] = replacementB[i];

        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000,
            expectedA,
            replacementA,
            "world-server-modulus-primary",
            "Replace primary world-server modulus"
        });

        operations.push_back({
            0x1010,
            expectedB,
            replacementB,
            "world-server-modulus-secondary",
            "Replace secondary world-server modulus"
        });

        std::vector<bfa_client_builder::AppliedPatch> applied;
        size_t failedIndex = 999;
        bfa_client_builder::PatchPlanError planError =
            bfa_client_builder::PatchPlanError::None;
        bfa_client_builder::PatchTargetError targetError =
            bfa_client_builder::PatchTargetError::None;

        if (!bfa_client_builder::applyPatchPlan(
                data, image, operations, applied,
                failedIndex, planError, targetError))
            return false;

        return data == expectedData &&
            applied.size() == 2 &&
            applied[0].rva == 0x1000 &&
            applied[0].fileOffset == 0x400 &&
            applied[0].originalBytes == expectedA &&
            applied[0].replacementBytes == replacementA &&
            applied[0].patchId == "world-server-modulus-primary" &&
            applied[0].description == "Replace primary world-server modulus" &&
            applied[1].rva == 0x1010 &&
            applied[1].fileOffset == 0x410 &&
            applied[1].originalBytes == expectedB &&
            applied[1].replacementBytes == replacementB &&
            applied[1].patchId == "world-server-modulus-secondary" &&
            applied[1].description == "Replace secondary world-server modulus" &&
            failedIndex == static_cast<size_t>(-1) &&
            planError == bfa_client_builder::PatchPlanError::None &&
            targetError == bfa_client_builder::PatchTargetError::None;
    }


    bool testPatchPlanContextFailureIsAtomic()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expectedA = {0x11, 0x22};
        const std::vector<uint8_t> replacementA = {0xAA, 0xBB};
        const std::vector<uint8_t> expectedB = {0x33, 0x44};
        const std::vector<uint8_t> replacementB = {0xCC, 0xDD};

        data[0x400] = 0x11;
        data[0x401] = 0x22;
        data[0x402] = 0x77;

        data[0x410] = 0x33;
        data[0x411] = 0x44;
        data[0x412] = 0x99;

        const std::vector<uint8_t> originalData = data;

        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000,
            expectedA,
            replacementA,
            "context-atomic-primary",
            "Context atomicity primary patch",
            {0x77}
        });

        operations.push_back({
            0x1010,
            expectedB,
            replacementB,
            "context-atomic-secondary",
            "Context atomicity secondary patch",
            {0x55}
        });

        std::vector<bfa_client_builder::AppliedPatch> applied;
        size_t failedIndex = 999;
        bfa_client_builder::PatchPlanError planError =
            bfa_client_builder::PatchPlanError::None;
        bfa_client_builder::PatchTargetError targetError =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::applyPatchPlan(
                data, image, operations, applied,
                failedIndex, planError, targetError))
            return false;

        return data == originalData &&
            applied.empty() &&
            failedIndex == 1 &&
            planError == bfa_client_builder::PatchPlanError::PatchTargetRejected &&
            targetError == bfa_client_builder::PatchTargetError::ContextBytesMismatch;
    }

    bool testPatchPlanFailureIsAtomic()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expectedA = {0x11, 0x22};
        const std::vector<uint8_t> replacementA = {0xAA, 0xBB};
        const std::vector<uint8_t> expectedB = {0x33, 0x44};
        const std::vector<uint8_t> replacementB = {0xCC, 0xDD};

        data[0x400] = 0x11;
        data[0x401] = 0x22;
        data[0x410] = 0x99;
        data[0x411] = 0x44;

        const std::vector<uint8_t> originalData = data;

        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000,
            expectedA,
            replacementA,
            "atomic-primary",
            "Atomicity test primary patch"
        });

        operations.push_back({
            0x1010,
            expectedB,
            replacementB,
            "atomic-secondary",
            "Atomicity test secondary patch"
        });

        std::vector<bfa_client_builder::AppliedPatch> applied;
        size_t failedIndex = 999;
        bfa_client_builder::PatchPlanError planError =
            bfa_client_builder::PatchPlanError::None;
        bfa_client_builder::PatchTargetError targetError =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::applyPatchPlan(
                data, image, operations, applied,
                failedIndex, planError, targetError))
            return false;

        return data == originalData &&
            applied.empty() &&
            failedIndex == 1 &&
            planError == bfa_client_builder::PatchPlanError::PatchTargetRejected &&
            targetError == bfa_client_builder::PatchTargetError::OriginalBytesMismatch;
    }

    bool testPatchPlanOverlappingTargetsRejected()
    {
        PeImage image;
        PeParseError parseError = PeParseError::None;
        std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, parseError))
            return false;

        const std::vector<uint8_t> expected = {0x00, 0x00, 0x00, 0x00};
        const std::vector<uint8_t> replacementA = {0xAA, 0xBB, 0xCC, 0xDD};
        const std::vector<uint8_t> replacementB = {0x11, 0x22, 0x33, 0x44};
        const std::vector<uint8_t> originalData = data;

        std::vector<bfa_client_builder::PatchOperation> operations;

        operations.push_back({
            0x1000,
            expected,
            replacementA,
            "overlap-primary",
            "Overlap test primary patch"
        });

        operations.push_back({
            0x1002,
            expected,
            replacementB,
            "overlap-secondary",
            "Overlap test secondary patch"
        });

        std::vector<bfa_client_builder::AppliedPatch> applied;
        size_t failedIndex = 999;
        bfa_client_builder::PatchPlanError planError =
            bfa_client_builder::PatchPlanError::None;
        bfa_client_builder::PatchTargetError targetError =
            bfa_client_builder::PatchTargetError::None;

        if (bfa_client_builder::applyPatchPlan(
                data, image, operations, applied,
                failedIndex, planError, targetError))
            return false;

        return data == originalData &&
            applied.empty() &&
            failedIndex == 1 &&
            planError == bfa_client_builder::PatchPlanError::OverlappingTargets &&
            targetError == bfa_client_builder::PatchTargetError::None;
    }

    bool testBfaHeaderRangeMapping()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (!rvaRangeToFileOffset(image, 0x3F0, 0x10, fileOffset))
            return false;

        return fileOffset == 0x3F0;
    }

    bool testBfaHeaderRangeCannotCrossBoundary()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (rvaRangeToFileOffset(image, 0x3F8, 0x10, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaSectionRangeMapping()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (!rvaRangeToFileOffset(image, 0x1000, 16, fileOffset))
            return false;

        return fileOffset == 0x400;
    }

    bool testBfaSectionRangeEndingAtRawBoundary()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        const uint32_t sectionRva = 0x25DF000;
        const uint32_t sectionRawSize = 0x2F5800;
        const uint32_t sectionRawOffset = 0x25DDC00;
        const uint32_t rangeLength = 0x10;
        const uint32_t rva = sectionRva + sectionRawSize - rangeLength;

        size_t fileOffset = 999;

        if (!rvaRangeToFileOffset(image, rva, rangeLength, fileOffset))
            return false;

        return fileOffset == sectionRawOffset + sectionRawSize - rangeLength;
    }

    bool testBfaSectionRangeCannotCrossRawBoundary()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        const uint32_t rva = 0x25DF000 + 0x2F5800 - 8;
        size_t fileOffset = 999;

        if (rvaRangeToFileOffset(image, rva, 16, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaZeroLengthRangeRejected()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (rvaRangeToFileOffset(image, 0x1000, 0, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaRangePastImageEndRejected()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (rvaRangeToFileOffset(image, image.imageSize - 4, 8, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaRangeAdditionOverflowRejected()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;
        const size_t length = std::numeric_limits<size_t>::max();

        if (rvaRangeToFileOffset(image, 1, length, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaHeaderRvaMapping()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (!rvaToFileOffset(image, 0x3FF, fileOffset))
            return false;

        return fileOffset == 0x3FF;
    }

    bool testBfaHeaderBoundaryIsNotMapped()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (rvaToFileOffset(image, 0x400, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaTextSectionStartMapping()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 0;

        if (!rvaToFileOffset(image, 0x1000, fileOffset))
            return false;

        return fileOffset == 0x400;
    }

    bool testBfaTextLastRawByteMapping()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        const uint32_t rva = 0x1000 + 0x2116A00 - 1;
        const size_t expectedOffset = 0x400 + 0x2116A00 - 1;
        size_t fileOffset = 0;

        if (!rvaToFileOffset(image, rva, fileOffset))
            return false;

        return fileOffset == expectedOffset;
    }

    bool testBfaDataLastRawByteMapping()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        const uint32_t rva = 0x25DF000 + 0x2F5800 - 1;
        const size_t expectedOffset = 0x25DDC00 + 0x2F5800 - 1;
        size_t fileOffset = 0;

        if (!rvaToFileOffset(image, rva, fileOffset))
            return false;

        return fileOffset == expectedOffset;
    }

    bool testBfaDataVirtualOnlyRvaIsNotMapped()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        const uint32_t firstVirtualOnlyRva = 0x25DF000 + 0x2F5800;
        size_t fileOffset = 999;

        if (rvaToFileOffset(image, firstVirtualOnlyRva, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaInterSectionGapIsNotMapped()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        const uint32_t gapRva = 0x1000 + 0x2116A00;
        size_t fileOffset = 999;

        if (rvaToFileOffset(image, gapRva, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfaImageEndIsNotMapped()
    {
        PeImage image;
        PeParseError error = PeParseError::None;
        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
            return false;

        size_t fileOffset = 999;

        if (rvaToFileOffset(image, image.imageSize, fileOffset))
            return false;

        return fileOffset == 0;
    }

    bool testBfa35662ReferenceLayout()
    {
        PeImage image;
        PeParseError error = PeParseError::None;

        const std::vector<uint8_t> data = makeBfa35662Fixture();

        if (!parsePeImage(data, image, error))
        {
            std::cerr << "  BFA fixture rejected: "
                      << bfa_client_builder::peParseErrorMessage(error)
                      << '\n';
            return false;
        }

        if (image.machine != 0x8664 ||
            image.sectionCount != 8 ||
            image.timestamp != 1598309257 ||
            image.optionalHeaderMagic != 0x020B ||
            image.imageBase != 0x140000000ULL ||
            image.sectionAlignment != 0x1000 ||
            image.fileAlignment != 0x200 ||
            image.imageSize != 0x2EFE000 ||
            image.headersSize != 0x400 ||
            image.peOffset != 0x168)
        {
            std::cerr << "  BFA PE header metadata mismatch\n";
            return false;
        }

        struct ExpectedSection
        {
            const char* name;
            uint32_t virtualSize;
            uint32_t virtualAddress;
            uint32_t rawSize;
            uint32_t rawOffset;
            uint32_t characteristics;
        };

        const ExpectedSection expected[] =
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

        if (image.sections.size() != 8)
        {
            std::cerr << "  BFA section count mismatch\n";
            return false;
        }

        for (size_t i = 0; i < 8; ++i)
        {
            const bfa_client_builder::PeSection& actual = image.sections[i];

            if (actual.name != expected[i].name ||
                actual.virtualSize != expected[i].virtualSize ||
                actual.virtualAddress != expected[i].virtualAddress ||
                actual.rawSize != expected[i].rawSize ||
                actual.rawOffset != expected[i].rawOffset ||
                actual.characteristics != expected[i].characteristics)
            {
                std::cerr << "  BFA section mismatch at index " << i << '\n';
                return false;
            }
        }

        return true;
    }

    struct TestCase
    {
        const char* name;
        bool (*run)();
    };

    const TestCase TestCases[] =
    {
        {"valid one-section PE", testValidOneSection},
        {"valid eight-section PE", testValidEightSections},
        {"truncated DOS header", testTruncatedDosHeader},
        {"invalid DOS signature", testInvalidDosSignature},
        {"invalid PE offset", testInvalidPeOffset},
        {"truncated PE signature", testTruncatedPeSignature},
        {"invalid PE signature", testInvalidPeSignature},
        {"truncated COFF header", testTruncatedCoffHeader},
        {"unsupported machine", testUnsupportedMachine},
        {"zero section count", testZeroSectionCount},
        {"excessive section count", testExcessiveSectionCount},
        {"truncated optional header", testTruncatedOptionalHeader},
        {"optional header too small", testOptionalHeaderTooSmall},
        {"unsupported optional header", testUnsupportedOptionalHeader},
        {"zero section alignment", testZeroSectionAlignment},
        {"non-power-of-two file alignment", testNonPowerOfTwoFileAlignment},
        {"non-power-of-two section alignment", testNonPowerOfTwoSectionAlignment},
        {"misaligned headers size", testMisalignedHeadersSize},
        {"misaligned image size", testMisalignedImageSize},
        {"misaligned section raw offset", testMisalignedSectionRawOffset},
        {"misaligned section raw size", testMisalignedSectionRawSize},
        {"misaligned section virtual address", testMisalignedSectionVirtualAddress},
        {"section virtual range out of bounds", testSectionVirtualRangeOutOfBounds},
        {"truncated section table", testTruncatedSectionTable},
        {"headers size smaller than section table", testHeadersSizeSmallerThanSectionTable},
        {"section raw data before headers", testSectionRawDataBeforeHeaders},
        {"section raw data out of bounds", testSectionRawDataOutOfBounds},
        {"overlapping raw sections", testOverlappingRawSections},
        {"non-overlapping virtual sections", testNonOverlappingVirtualSections},
        {"touching virtual section boundaries", testTouchingVirtualSectionBoundaries},
        {"overlapping virtual sections", testOverlappingVirtualSections},
        {"zero-raw-size section", testZeroRawSizeSection},
        {"zero-raw-size section with virtual overlap", testZeroRawSizeSectionWithVirtualOverlap},
        {"zero virtual size uses raw extent", testZeroVirtualSizeUsesRawExtent},
        {"zero raw and virtual extent", testZeroRawAndVirtualExtent},
        {"low-alignment PE", testLowAlignmentPe},
        {"patch target valid", testPatchTargetValid},
        {"patch target context valid", testPatchTargetContextValid},
        {"patch target context mismatch", testPatchTargetContextMismatch},
        {"patch target context out of bounds", testPatchTargetContextOutOfBounds},
        {"patch target original bytes mismatch", testPatchTargetOriginalBytesMismatch},
        {"patch target empty expected bytes", testPatchTargetEmptyExpectedBytes},
        {"patch target replacement size mismatch", testPatchTargetReplacementSizeMismatch},
        {"patch target unmapped RVA", testPatchTargetUnmappedRva},
        {"patch target file range out of bounds", testPatchTargetFileRangeOutOfBounds},
        {"patch apply valid", testPatchApplyValid},
        {"patch apply mismatch leaves data unchanged", testPatchApplyOriginalBytesMismatchLeavesDataUnchanged},
        {"patch apply unmapped RVA leaves data unchanged", testPatchApplyUnmappedRvaLeavesDataUnchanged},
        {"patch apply size mismatch leaves data unchanged", testPatchApplySizeMismatchLeavesDataUnchanged},
        {"patch apply captures evidence", testPatchApplyCapturesEvidence},
        {"patch apply failure resets evidence", testPatchApplyFailureResetsEvidence},
        {"patch catalog valid", testPatchCatalogValid},
        {"patch catalog rejects empty ID", testPatchCatalogRejectsEmptyId},
        {"patch catalog rejects whitespace ID", testPatchCatalogRejectsWhitespaceId},
        {"patch catalog rejects duplicate IDs", testPatchCatalogRejectsDuplicateIds},
        {"patch plan rejects invalid catalog", testPatchPlanRejectsInvalidCatalog},
        {"patch plan rejects duplicate catalog IDs", testPatchPlanRejectsDuplicateCatalogIds},
        {"patch plan valid", testPatchPlanValid},
        {"patch plan context failure is atomic", testPatchPlanContextFailureIsAtomic},
        {"patch plan failure is atomic", testPatchPlanFailureIsAtomic},
        {"patch plan overlapping targets rejected", testPatchPlanOverlappingTargetsRejected},
        {"BFA header range mapping", testBfaHeaderRangeMapping},
        {"BFA header range cannot cross boundary", testBfaHeaderRangeCannotCrossBoundary},
        {"BFA section range mapping", testBfaSectionRangeMapping},
        {"BFA section range ending at raw boundary", testBfaSectionRangeEndingAtRawBoundary},
        {"BFA section range cannot cross raw boundary", testBfaSectionRangeCannotCrossRawBoundary},
        {"BFA zero-length range rejected", testBfaZeroLengthRangeRejected},
        {"BFA range past image end rejected", testBfaRangePastImageEndRejected},
        {"BFA range addition overflow rejected", testBfaRangeAdditionOverflowRejected},
        {"BFA header RVA mapping", testBfaHeaderRvaMapping},
        {"BFA header boundary is not mapped", testBfaHeaderBoundaryIsNotMapped},
        {"BFA .text section start mapping", testBfaTextSectionStartMapping},
        {"BFA .text last raw byte mapping", testBfaTextLastRawByteMapping},
        {"BFA .data last raw byte mapping", testBfaDataLastRawByteMapping},
        {"BFA .data virtual-only RVA is not mapped", testBfaDataVirtualOnlyRvaIsNotMapped},
        {"BFA inter-section gap is not mapped", testBfaInterSectionGapIsNotMapped},
        {"BFA image end is not mapped", testBfaImageEndIsNotMapped},
        {"BFA 35662 reference layout", testBfa35662ReferenceLayout},
        {"zero file alignment", testZeroFileAlignment},
        {"zero image size", testZeroImageSize},
        {"zero headers size", testZeroHeadersSize},
        {"file alignment above maximum", testFileAlignmentAboveMaximum},
        {"invalid low-alignment combination", testInvalidLowAlignmentCombination},
        {"low-alignment raw offset mismatch", testLowAlignmentRawOffsetMismatch},
        {"raw section range extends past EOF", testRawSectionRangeExtendsPastEndOfFile},
        {"headers size exceeds file size", testHeadersSizeExceedsFileSize},
        {"output reset after parse failure", testOutputResetAfterFailure}
    };
}

int main()
{
    const size_t testCount = sizeof(TestCases) / sizeof(TestCases[0]);
    size_t passed = 0;
    size_t failed = 0;

    std::cout << "========== PE IMAGE TESTS ==========\n";

    for (size_t i = 0; i < testCount; ++i)
    {
        const bool result = TestCases[i].run();

        if (result)
        {
            ++passed;
            std::cout << "PASS: " << TestCases[i].name << '\n';
        }
        else
        {
            ++failed;
            std::cout << "FAIL: " << TestCases[i].name << '\n';
        }
    }

    std::cout << "\n========== TEST SUMMARY ==========\n";
    std::cout << "Total:  " << testCount << '\n';
    std::cout << "Passed: " << passed << '\n';
    std::cout << "Failed: " << failed << '\n';

    if (failed != 0)
        return 1;

    std::cout << "\nALL PE IMAGE TESTS PASSED\n";
    return 0;
}
