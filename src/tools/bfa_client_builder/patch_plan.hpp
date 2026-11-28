#pragma once

#include "patch_apply.hpp"

#include <cstddef>
#include <cstdint>
#include <cctype>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    struct PatchOperation
    {
        uint32_t rva;
        std::vector<uint8_t> expectedOriginal;
        std::vector<uint8_t> replacement;
        std::vector<uint8_t> expectedContextAfter;
        std::string patchId;
        std::string description;

        PatchOperation(
            uint32_t operationRva,
            const std::vector<uint8_t>& expected,
            const std::vector<uint8_t>& replacementBytes,
            const std::string& operationId = std::string(),
            const std::string& operationDescription = std::string(),
            const std::vector<uint8_t>& contextAfter = std::vector<uint8_t>())
            : rva(operationRva),
              expectedOriginal(expected),
              replacement(replacementBytes),
              expectedContextAfter(contextAfter),
              patchId(operationId),
              description(operationDescription)
        {
        }
    };

    enum class PatchPlanError
    {
        None,
        PatchTargetRejected,
        OverlappingTargets,
        EmptyPatchId,
        DuplicatePatchId
    };

    inline const char* patchPlanErrorMessage(PatchPlanError error)
    {
        switch (error)
        {
            case PatchPlanError::None:
                return "No error";

            case PatchPlanError::PatchTargetRejected:
                return "A patch target was rejected";

            case PatchPlanError::OverlappingTargets:
                return "Patch targets overlap";

            case PatchPlanError::EmptyPatchId:
                return "Patch operation ID is empty or whitespace-only";

            case PatchPlanError::DuplicatePatchId:
                return "Patch operation ID is duplicated";
        }

        return "Unknown patch plan error";
    }

    inline bool isWhitespaceOnlyPatchId(const std::string& patchId)
    {
        if (patchId.empty())
            return true;

        for (size_t i = 0; i < patchId.size(); ++i)
        {
            const unsigned char character =
                static_cast<unsigned char>(patchId[i]);

            if (std::isspace(character) == 0)
                return false;
        }

        return true;
    }

    inline bool validatePatchCatalog(
        const std::vector<PatchOperation>& operations,
        size_t& invalidOperationIndex,
        PatchPlanError& error)
    {
        invalidOperationIndex = static_cast<size_t>(-1);
        error = PatchPlanError::None;

        for (size_t i = 0; i < operations.size(); ++i)
        {
            if (isWhitespaceOnlyPatchId(operations[i].patchId))
            {
                invalidOperationIndex = i;
                error = PatchPlanError::EmptyPatchId;
                return false;
            }

            for (size_t j = 0; j < i; ++j)
            {
                if (operations[i].patchId == operations[j].patchId)
                {
                    invalidOperationIndex = i;
                    error = PatchPlanError::DuplicatePatchId;
                    return false;
                }
            }
        }

        return true;
    }

    inline bool applyPatchPlan(
        std::vector<uint8_t>& workingData,
        const PeImage& image,
        const std::vector<PatchOperation>& operations,
        std::vector<AppliedPatch>& appliedPatches,
        size_t& failedOperationIndex,
        PatchPlanError& planError,
        PatchTargetError& targetError)
    {
        appliedPatches.clear();
        failedOperationIndex = static_cast<size_t>(-1);
        planError = PatchPlanError::None;
        targetError = PatchTargetError::None;

        if (!validatePatchCatalog(
                operations,
                failedOperationIndex,
                planError))
        {
            return false;
        }

        std::vector<size_t> offsets;
        offsets.reserve(operations.size());

        // Preflight every operation against the original working buffer.
        for (size_t i = 0; i < operations.size(); ++i)
        {
            const PatchOperation& operation = operations[i];
            size_t offset = 0;

            if (!validatePatchTarget(
                    workingData,
                    image,
                    operation.rva,
                    operation.expectedOriginal,
                    operation.replacement,
                    offset,
                    targetError,
                    operation.expectedContextAfter))
            {
                failedOperationIndex = i;
                planError = PatchPlanError::PatchTargetRejected;
                return false;
            }

            const size_t length = operation.expectedOriginal.size();

            // Reject overlapping file ranges before performing any writes.
            for (size_t j = 0; j < offsets.size(); ++j)
            {
                const size_t previousOffset = offsets[j];
                const size_t previousLength =
                    operations[j].expectedOriginal.size();

                if (offset < previousOffset + previousLength &&
                    previousOffset < offset + length)
                {
                    failedOperationIndex = i;
                    planError = PatchPlanError::OverlappingTargets;
                    return false;
                }
            }

            offsets.push_back(offset);
        }

        // Apply to a separate buffer. The caller's buffer remains untouched
        // unless every operation succeeds.
        std::vector<uint8_t> stagedData = workingData;
        std::vector<AppliedPatch> pendingPatches;
        pendingPatches.reserve(operations.size());

        for (size_t i = 0; i < operations.size(); ++i)
        {
            const PatchOperation& operation = operations[i];
            AppliedPatch applied;

            if (!applyPatchOperation(
                    stagedData,
                    image,
                    operation.rva,
                    operation.expectedOriginal,
                    operation.replacement,
                    applied,
                    targetError,
                    operation.expectedContextAfter))
            {
                failedOperationIndex = i;
                planError = PatchPlanError::PatchTargetRejected;
                return false;
            }

            applied.patchId = operation.patchId;
            applied.description = operation.description;
            pendingPatches.push_back(applied);
        }

        // Commit only after every operation has succeeded.
        workingData.swap(stagedData);
        appliedPatches.swap(pendingPatches);

        return true;
    }
}
