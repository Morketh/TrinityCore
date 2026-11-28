#pragma once

#include "pe_image.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bfa_client_builder
{
    enum class PatchTargetError
    {
        None,
        EmptyExpectedBytes,
        ReplacementSizeMismatch,
        RvaNotFileBacked,
        FileRangeOutOfBounds,
        OriginalBytesMismatch,
        ContextOutOfBounds,
        ContextBytesMismatch
    };

    inline const char* patchTargetErrorMessage(PatchTargetError error)
    {
        switch (error)
        {
            case PatchTargetError::None:
                return "No error";

            case PatchTargetError::EmptyExpectedBytes:
                return "Expected original bytes are empty";

            case PatchTargetError::ReplacementSizeMismatch:
                return "Replacement size differs from expected original size";

            case PatchTargetError::RvaNotFileBacked:
                return "RVA range is not entirely file-backed";

            case PatchTargetError::FileRangeOutOfBounds:
                return "Translated file range exceeds input data";

            case PatchTargetError::OriginalBytesMismatch:
                return "Original bytes do not match expected bytes";

            case PatchTargetError::ContextOutOfBounds:
                return "Patch context extends beyond input data";

            case PatchTargetError::ContextBytesMismatch:
                return "Patch context does not match expected bytes";
        }

        return "Unknown patch target error";
    }

    inline bool validatePatchTarget(
        const std::vector<uint8_t>& data,
        const PeImage& image,
        uint32_t rva,
        const std::vector<uint8_t>& expectedOriginal,
        const std::vector<uint8_t>& replacement,
        size_t& fileOffset,
        PatchTargetError& error,
        const std::vector<uint8_t>& expectedContextAfter = std::vector<uint8_t>())
    {
        fileOffset = 0;
        error = PatchTargetError::None;

        if (expectedOriginal.empty())
        {
            error = PatchTargetError::EmptyExpectedBytes;
            return false;
        }

        if (replacement.size() != expectedOriginal.size())
        {
            error = PatchTargetError::ReplacementSizeMismatch;
            return false;
        }

        size_t translatedOffset = 0;

        if (!rvaRangeToFileOffset(
                image,
                rva,
                expectedOriginal.size(),
                translatedOffset))
        {
            error = PatchTargetError::RvaNotFileBacked;
            return false;
        }

        if (translatedOffset > data.size() ||
            expectedOriginal.size() > data.size() - translatedOffset)
        {
            error = PatchTargetError::FileRangeOutOfBounds;
            return false;
        }

        for (size_t i = 0; i < expectedOriginal.size(); ++i)
        {
            if (data[translatedOffset + i] != expectedOriginal[i])
            {
                error = PatchTargetError::OriginalBytesMismatch;
                return false;
            }
        }

        const size_t contextOffset = translatedOffset + expectedOriginal.size();

        if (expectedContextAfter.size() > data.size() - contextOffset)
        {
            error = PatchTargetError::ContextOutOfBounds;
            return false;
        }

        for (size_t i = 0; i < expectedContextAfter.size(); ++i)
        {
            if (data[contextOffset + i] != expectedContextAfter[i])
            {
                error = PatchTargetError::ContextBytesMismatch;
                return false;
            }
        }

        fileOffset = translatedOffset;
        return true;
    }
}
