#pragma once

#include "patch_plan.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    struct PatchEvidence
    {
        std::string patchId;
        uint32_t rva;
        std::vector<uint8_t> originalBytes;
        std::vector<uint8_t> replacementBytes;
        std::string source;
        std::string observation;
    };

    enum class PatchEvidenceError
    {
        None,
        OperationEvidenceCountMismatch,
        EmptyPatchId,
        DuplicatePatchId,
        EmptySource,
        EmptyObservation,
        EmptyOriginalBytes,
        EmptyReplacementBytes,
        PatchIdMismatch,
        RvaMismatch,
        OriginalBytesMismatch,
        ReplacementBytesMismatch
    };

    inline const char* patchEvidenceErrorMessage(PatchEvidenceError error)
    {
        switch (error)
        {
            case PatchEvidenceError::None:
                return "No error";
            case PatchEvidenceError::OperationEvidenceCountMismatch:
                return "Patch operation and evidence counts do not match";
            case PatchEvidenceError::EmptyPatchId:
                return "Evidence contains an empty patch ID";
            case PatchEvidenceError::DuplicatePatchId:
                return "Evidence contains a duplicate patch ID";
            case PatchEvidenceError::EmptySource:
                return "Evidence source is empty";
            case PatchEvidenceError::EmptyObservation:
                return "Evidence observation is empty";
            case PatchEvidenceError::EmptyOriginalBytes:
                return "Evidence original bytes are empty";
            case PatchEvidenceError::EmptyReplacementBytes:
                return "Evidence replacement bytes are empty";
            case PatchEvidenceError::PatchIdMismatch:
                return "Evidence patch ID does not match the operation";
            case PatchEvidenceError::RvaMismatch:
                return "Evidence RVA does not match the operation";
            case PatchEvidenceError::OriginalBytesMismatch:
                return "Evidence original bytes do not match the operation";
            case PatchEvidenceError::ReplacementBytesMismatch:
                return "Evidence replacement bytes do not match the operation";
        }

        return "Unknown patch evidence error";
    }

    inline bool validatePatchEvidenceCatalog(
        const std::vector<PatchOperation>& operations,
        const std::vector<PatchEvidence>& evidence,
        PatchEvidenceError& error,
        size_t& failedIndex)
    {
        error = PatchEvidenceError::None;
        failedIndex = static_cast<size_t>(-1);

        if (operations.size() != evidence.size())
        {
            error = PatchEvidenceError::OperationEvidenceCountMismatch;
            return false;
        }

        for (size_t index = 0; index < evidence.size(); ++index)
        {
            const PatchEvidence& record = evidence[index];

            failedIndex = index;

            if (record.patchId.empty())
            {
                error = PatchEvidenceError::EmptyPatchId;
                return false;
            }

            for (size_t previous = 0; previous < index; ++previous)
            {
                if (evidence[previous].patchId == record.patchId)
                {
                    error = PatchEvidenceError::DuplicatePatchId;
                    return false;
                }
            }

            if (record.source.empty())
            {
                error = PatchEvidenceError::EmptySource;
                return false;
            }

            if (record.observation.empty())
            {
                error = PatchEvidenceError::EmptyObservation;
                return false;
            }

            if (record.originalBytes.empty())
            {
                error = PatchEvidenceError::EmptyOriginalBytes;
                return false;
            }

            if (record.replacementBytes.empty())
            {
                error = PatchEvidenceError::EmptyReplacementBytes;
                return false;
            }

            const PatchOperation& operation = operations[index];

            if (record.patchId != operation.patchId)
            {
                error = PatchEvidenceError::PatchIdMismatch;
                return false;
            }

            if (record.rva != operation.rva)
            {
                error = PatchEvidenceError::RvaMismatch;
                return false;
            }

            if (record.originalBytes != operation.expectedOriginal)
            {
                error = PatchEvidenceError::OriginalBytesMismatch;
                return false;
            }

            if (record.replacementBytes != operation.replacement)
            {
                error = PatchEvidenceError::ReplacementBytesMismatch;
                return false;
            }
        }

        failedIndex = static_cast<size_t>(-1);
        return true;
    }
}