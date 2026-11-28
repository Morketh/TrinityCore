#pragma once

#include "atomic_output.hpp"
#include "executable_identity.hpp"
#include "patch_evidence.hpp"
#include "patch_plan.hpp"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    enum class PatchPipelineError
    {
        None,
        EmptyPatchPlan,
        EvidenceRejected,
        PatchPlanRejected,
        OutputDigestFailed,
        OutputWriteFailed,
        OutputVerificationFailed
    };

    struct PatchPipelineReport
    {
        std::vector<AppliedPatch> appliedPatches;
        std::string outputSha256;
        size_t outputSize;
        bool verifiedOnDisk;

        PatchPipelineReport()
            : outputSize(0),
              verifiedOnDisk(false)
        {
        }
    };

    inline const char* patchPipelineErrorMessage(PatchPipelineError error)
    {
        switch (error)
        {
            case PatchPipelineError::None:
                return "No error";
            case PatchPipelineError::EmptyPatchPlan:
                return "Patch plan contains no operations";
            case PatchPipelineError::EvidenceRejected:
                return "Patch evidence validation failed";
            case PatchPipelineError::PatchPlanRejected:
                return "Patch plan validation or application failed";
            case PatchPipelineError::OutputDigestFailed:
                return "Could not calculate output SHA-256";
            case PatchPipelineError::OutputWriteFailed:
                return "Could not publish patched executable";
            case PatchPipelineError::OutputVerificationFailed:
                return "Published output failed on-disk verification";
        }

        return "Unknown patch pipeline error";
    }

    inline bool buildPatchedExecutable(
        std::vector<uint8_t>& workingData,
        const PeImage& image,
        const std::vector<PatchOperation>& operations,
        const std::vector<PatchEvidence>& evidence,
        const std::string& outputPath,
        uint32_t outputMode,
        PatchPipelineReport& report,
        PatchPipelineError& pipelineError,
        size_t& failedOperationIndex,
        PatchPlanError& planError,
        PatchTargetError& targetError,
        PatchEvidenceError& evidenceError,
        size_t& failedEvidenceIndex,
        AtomicOutputError& outputError,
        int& systemError)
    {
        report = PatchPipelineReport();
        pipelineError = PatchPipelineError::None;
        failedOperationIndex = static_cast<size_t>(-1);
        planError = PatchPlanError::None;
        targetError = PatchTargetError::None;
        evidenceError = PatchEvidenceError::None;
        failedEvidenceIndex = static_cast<size_t>(-1);
        outputError = AtomicOutputError::None;
        systemError = 0;

        if (operations.empty())
        {
            pipelineError = PatchPipelineError::EmptyPatchPlan;
            return false;
        }

        // Every operation must carry a matching, complete evidence record
        // before any staging or publication work begins.
        if (!validatePatchEvidenceCatalog(
                operations,
                evidence,
                evidenceError,
                failedEvidenceIndex))
        {
            pipelineError = PatchPipelineError::EvidenceRejected;
            return false;
        }

        std::vector<uint8_t> stagedData = workingData;
        std::vector<AppliedPatch> appliedPatches;

        if (!applyPatchPlan(
                stagedData,
                image,
                operations,
                appliedPatches,
                failedOperationIndex,
                planError,
                targetError))
        {
            pipelineError = PatchPipelineError::PatchPlanRejected;
            return false;
        }

        std::string outputDigest;

        if (!computeSha256Hex(stagedData, outputDigest))
        {
            pipelineError = PatchPipelineError::OutputDigestFailed;
            return false;
        }

        if (!writeFileAtomicallyNoReplace(
                outputPath,
                stagedData,
                outputMode,
                outputError,
                systemError))
        {
            pipelineError = PatchPipelineError::OutputWriteFailed;
            return false;
        }

        // Verify the published bytes on disk before declaring success.
        std::vector<uint8_t> publishedData;
        std::ifstream publishedFile(outputPath.c_str(), std::ios::binary);

        if (publishedFile)
        {
            publishedData.assign(
                std::istreambuf_iterator<char>(publishedFile),
                std::istreambuf_iterator<char>());
        }

        std::string publishedDigest;

        if (publishedData.size() != stagedData.size() ||
            !computeSha256Hex(publishedData, publishedDigest) ||
            publishedDigest != outputDigest)
        {
            pipelineError = PatchPipelineError::OutputVerificationFailed;
            return false;
        }

        workingData.swap(stagedData);
        report.appliedPatches.swap(appliedPatches);
        report.outputSha256.swap(outputDigest);
        report.outputSize = publishedData.size();
        report.verifiedOnDisk = true;

        return true;
    }
}
