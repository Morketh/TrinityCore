#pragma once

#include "patch_target.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    struct AppliedPatch
    {
        uint32_t rva;
        size_t fileOffset;
        std::vector<uint8_t> originalBytes;
        std::vector<uint8_t> replacementBytes;
        std::string patchId;
        std::string description;

        AppliedPatch()
            : rva(0),
              fileOffset(0)
        {
        }
    };

    inline bool applyPatchOperation(
        std::vector<uint8_t>& workingData,
        const PeImage& image,
        uint32_t rva,
        const std::vector<uint8_t>& expectedOriginal,
        const std::vector<uint8_t>& replacement,
        AppliedPatch& applied,
        PatchTargetError& error,
        const std::vector<uint8_t>& expectedContextAfter = std::vector<uint8_t>())
    {
        applied = AppliedPatch();
        error = PatchTargetError::None;

        size_t validatedOffset = 0;

        if (!validatePatchTarget(
                workingData,
                image,
                rva,
                expectedOriginal,
                replacement,
                validatedOffset,
                error,
                expectedContextAfter))
        {
            return false;
        }

        AppliedPatch pending;
        pending.rva = rva;
        pending.fileOffset = validatedOffset;
        pending.originalBytes.assign(
            workingData.begin() + validatedOffset,
            workingData.begin() + validatedOffset + expectedOriginal.size());
        pending.replacementBytes = replacement;

        std::copy(
            pending.replacementBytes.begin(),
            pending.replacementBytes.end(),
            workingData.data() + validatedOffset);

        applied.rva = pending.rva;
        applied.fileOffset = pending.fileOffset;
        applied.originalBytes.swap(pending.originalBytes);
        applied.replacementBytes.swap(pending.replacementBytes);

        return true;
    }

    inline bool applyPatchOperation(
        std::vector<uint8_t>& workingData,
        const PeImage& image,
        uint32_t rva,
        const std::vector<uint8_t>& expectedOriginal,
        const std::vector<uint8_t>& replacement,
        size_t& fileOffset,
        PatchTargetError& error,
        const std::vector<uint8_t>& expectedContextAfter = std::vector<uint8_t>())
    {
        fileOffset = 0;

        AppliedPatch applied;

        if (!applyPatchOperation(
                workingData,
                image,
                rva,
                expectedOriginal,
                replacement,
                applied,
                error,
                expectedContextAfter))
        {
            return false;
        }

        fileOffset = applied.fileOffset;
        return true;
    }
}
