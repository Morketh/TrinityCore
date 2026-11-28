#include "../patch_pipeline.hpp"
#include "pe_fixture.hpp"

#include <cerrno>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{
    struct TestEnvironment
    {
        std::string directory;
        std::string outputPath;
        std::vector<uint8_t> input;
        bfa_client_builder::PeImage image;
        std::vector<bfa_client_builder::PatchOperation> operations;
        std::vector<bfa_client_builder::PatchEvidence> evidence;

        bool initialize()
        {
            input = bfa_client_builder::tests::makePeFixture(
                bfa_client_builder::tests::validPe64Options());

            input[0x400] = 0x11;
            input[0x401] = 0x22;
            input[0x402] = 0x33;

            bfa_client_builder::PeParseError parseError =
                bfa_client_builder::PeParseError::None;

            if (!bfa_client_builder::parsePeImage(
                    input, image, parseError))
                return false;

            operations.push_back(
                bfa_client_builder::PatchOperation(
                    0x1000,
                    std::vector<uint8_t>{0x11, 0x22, 0x33},
                    std::vector<uint8_t>{0xAA, 0xBB, 0xCC},
                    "TEST-001",
                    "Synthetic pipeline test patch"));

            bfa_client_builder::PatchEvidence record;
            record.patchId = "TEST-001";
            record.rva = 0x1000;
            record.originalBytes.assign(
                operations[0].expectedOriginal.begin(),
                operations[0].expectedOriginal.end());
            record.replacementBytes.assign(
                operations[0].replacement.begin(),
                operations[0].replacement.end());
            record.source = "Synthetic PE fixture";
            record.observation = "Known bytes at fixture RVA 0x1000";
            evidence.push_back(record);

            return true;
        }

        bool createDirectory()
        {
            char directoryTemplate[] =
                "/tmp/bfa-patch-pipeline.XXXXXX";

            char* result = mkdtemp(directoryTemplate);

            if (result == nullptr)
                return false;

            directory.assign(result);
            outputPath = directory + "/patched.exe";
            return true;
        }

        void cleanup()
        {
            if (!outputPath.empty())
                unlink(outputPath.c_str());

            if (!directory.empty())
                rmdir(directory.c_str());
        }
    };

    bool fileExists(const std::string& path)
    {
        struct stat status;
        return stat(path.c_str(), &status) == 0;
    }

    bool readFile(
        const std::string& path,
        std::vector<uint8_t>& data)
    {
        std::ifstream input(path.c_str(), std::ios::binary);

        if (!input)
            return false;

        data.assign(
            std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>());

        return input.good() || input.eof();
    }

    bool testSuccessfulPipeline()
    {
        TestEnvironment environment;

        if (!environment.initialize() ||
            !environment.createDirectory())
            return false;

        std::vector<uint8_t> workingData = environment.input;

        bfa_client_builder::PatchPipelineReport report;
        bfa_client_builder::PatchPipelineError pipelineError;
        bfa_client_builder::PatchPlanError planError;
        bfa_client_builder::PatchTargetError targetError;
        bfa_client_builder::PatchEvidenceError evidenceError;
        bfa_client_builder::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            bfa_client_builder::buildPatchedExecutable(
                workingData,
                environment.image,
                environment.operations,
                environment.evidence,
                environment.outputPath,
                0644,
                report,
                pipelineError,
                failedOperationIndex,
                planError,
                targetError,
                evidenceError,
                failedEvidenceIndex,
                outputError,
                systemError);

        std::vector<uint8_t> outputData;
        const bool readable =
            readFile(environment.outputPath, outputData);

        bool passed = success &&
            pipelineError == bfa_client_builder::PatchPipelineError::None &&
            report.appliedPatches.size() == 1 &&
            report.appliedPatches[0].patchId == "TEST-001" &&
            !report.outputSha256.empty() &&
            report.verifiedOnDisk &&
            report.outputSize == workingData.size() &&
            readable &&
            outputData == workingData &&
            workingData[0x400] == 0xAA &&
            workingData[0x401] == 0xBB &&
            workingData[0x402] == 0xCC;

        environment.cleanup();
        return passed;
    }

    bool testRejectedPlanDoesNotPublish()
    {
        TestEnvironment environment;

        if (!environment.initialize() ||
            !environment.createDirectory())
            return false;

        environment.operations[0].expectedOriginal[0] = 0xFE;
        environment.evidence[0].originalBytes[0] = 0xFE;

        std::vector<uint8_t> workingData = environment.input;
        const std::vector<uint8_t> originalData = workingData;

        bfa_client_builder::PatchPipelineReport report;
        bfa_client_builder::PatchPipelineError pipelineError;
        bfa_client_builder::PatchPlanError planError;
        bfa_client_builder::PatchTargetError targetError;
        bfa_client_builder::PatchEvidenceError evidenceError;
        bfa_client_builder::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            bfa_client_builder::buildPatchedExecutable(
                workingData,
                environment.image,
                environment.operations,
                environment.evidence,
                environment.outputPath,
                0644,
                report,
                pipelineError,
                failedOperationIndex,
                planError,
                targetError,
                evidenceError,
                failedEvidenceIndex,
                outputError,
                systemError);

        const bool passed = !success &&
            pipelineError ==
                bfa_client_builder::PatchPipelineError::PatchPlanRejected &&
            planError == bfa_client_builder::PatchPlanError::PatchTargetRejected &&
            targetError == bfa_client_builder::PatchTargetError::OriginalBytesMismatch &&
            failedOperationIndex == 0 &&
            workingData == originalData &&
            !fileExists(environment.outputPath);

        environment.cleanup();
        return passed;
    }

    bool testExistingOutputIsPreserved()
    {
        TestEnvironment environment;

        if (!environment.initialize() ||
            !environment.createDirectory())
            return false;

        const std::vector<uint8_t> existing = {0xDE, 0xAD, 0xBE, 0xEF};

        {
            std::ofstream output(
                environment.outputPath.c_str(),
                std::ios::binary);

            if (!output)
            {
                environment.cleanup();
                return false;
            }

            output.write(
                reinterpret_cast<const char*>(existing.data()),
                static_cast<std::streamsize>(existing.size()));

            if (!output)
            {
                environment.cleanup();
                return false;
            }
        }

        std::vector<uint8_t> workingData = environment.input;
        const std::vector<uint8_t> originalData = workingData;

        bfa_client_builder::PatchPipelineReport report;
        bfa_client_builder::PatchPipelineError pipelineError;
        bfa_client_builder::PatchPlanError planError;
        bfa_client_builder::PatchTargetError targetError;
        bfa_client_builder::PatchEvidenceError evidenceError;
        bfa_client_builder::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            bfa_client_builder::buildPatchedExecutable(
                workingData,
                environment.image,
                environment.operations,
                environment.evidence,
                environment.outputPath,
                0644,
                report,
                pipelineError,
                failedOperationIndex,
                planError,
                targetError,
                evidenceError,
                failedEvidenceIndex,
                outputError,
                systemError);

        std::vector<uint8_t> actual;
        const bool readable = readFile(environment.outputPath, actual);

        const bool passed = !success &&
            pipelineError ==
                bfa_client_builder::PatchPipelineError::OutputWriteFailed &&
            outputError ==
                bfa_client_builder::AtomicOutputError::PublishFailed &&
            systemError == EEXIST &&
            workingData == originalData &&
            readable &&
            actual == existing;

        environment.cleanup();
        return passed;
    }

    bool testEmptyPlanRejected()
    {
        TestEnvironment environment;

        if (!environment.initialize() ||
            !environment.createDirectory())
            return false;

        environment.operations.clear();

        std::vector<uint8_t> workingData = environment.input;
        const std::vector<uint8_t> originalData = workingData;

        bfa_client_builder::PatchPipelineReport report;
        bfa_client_builder::PatchPipelineError pipelineError;
        bfa_client_builder::PatchPlanError planError;
        bfa_client_builder::PatchTargetError targetError;
        bfa_client_builder::PatchEvidenceError evidenceError;
        bfa_client_builder::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            bfa_client_builder::buildPatchedExecutable(
                workingData,
                environment.image,
                environment.operations,
                environment.evidence,
                environment.outputPath,
                0644,
                report,
                pipelineError,
                failedOperationIndex,
                planError,
                targetError,
                evidenceError,
                failedEvidenceIndex,
                outputError,
                systemError);

        const bool passed = !success &&
            pipelineError ==
                bfa_client_builder::PatchPipelineError::EmptyPatchPlan &&
            workingData == originalData &&
            !fileExists(environment.outputPath);

        environment.cleanup();
        return passed;
    }

    bool testMissingEvidenceDoesNotPublish()
    {
        TestEnvironment environment;

        if (!environment.initialize() ||
            !environment.createDirectory())
            return false;

        environment.evidence.clear();

        std::vector<uint8_t> workingData = environment.input;
        const std::vector<uint8_t> originalData = workingData;

        bfa_client_builder::PatchPipelineReport report;
        bfa_client_builder::PatchPipelineError pipelineError;
        bfa_client_builder::PatchPlanError planError;
        bfa_client_builder::PatchTargetError targetError;
        bfa_client_builder::PatchEvidenceError evidenceError;
        bfa_client_builder::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            bfa_client_builder::buildPatchedExecutable(
                workingData,
                environment.image,
                environment.operations,
                environment.evidence,
                environment.outputPath,
                0644,
                report,
                pipelineError,
                failedOperationIndex,
                planError,
                targetError,
                evidenceError,
                failedEvidenceIndex,
                outputError,
                systemError);

        const bool passed = !success &&
            pipelineError ==
                bfa_client_builder::PatchPipelineError::EvidenceRejected &&
            evidenceError ==
                bfa_client_builder::PatchEvidenceError::
                    OperationEvidenceCountMismatch &&
            workingData == originalData &&
            !fileExists(environment.outputPath);

        environment.cleanup();
        return passed;
    }

    bool testMismatchedEvidenceDoesNotPublish()
    {
        TestEnvironment environment;

        if (!environment.initialize() ||
            !environment.createDirectory())
            return false;

        environment.evidence[0].rva = 0x5678;

        std::vector<uint8_t> workingData = environment.input;
        const std::vector<uint8_t> originalData = workingData;

        bfa_client_builder::PatchPipelineReport report;
        bfa_client_builder::PatchPipelineError pipelineError;
        bfa_client_builder::PatchPlanError planError;
        bfa_client_builder::PatchTargetError targetError;
        bfa_client_builder::PatchEvidenceError evidenceError;
        bfa_client_builder::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            bfa_client_builder::buildPatchedExecutable(
                workingData,
                environment.image,
                environment.operations,
                environment.evidence,
                environment.outputPath,
                0644,
                report,
                pipelineError,
                failedOperationIndex,
                planError,
                targetError,
                evidenceError,
                failedEvidenceIndex,
                outputError,
                systemError);

        const bool passed = !success &&
            pipelineError ==
                bfa_client_builder::PatchPipelineError::EvidenceRejected &&
            evidenceError ==
                bfa_client_builder::PatchEvidenceError::RvaMismatch &&
            failedEvidenceIndex == 0 &&
            workingData == originalData &&
            !fileExists(environment.outputPath);

        environment.cleanup();
        return passed;
    }

    bool runTest(const char* name, bool (*test)())
    {
        const bool passed = test();

        if (passed)
            std::cout << "[PASS] ";
        else
            std::cout << "[FAIL] ";

        std::cout << name << '\n';
        return passed;
    }
}

int main()
{
    int passed = 0;
    int failed = 0;

    const bool results[] =
    {
        runTest("Successful patch pipeline", testSuccessfulPipeline),
        runTest("Rejected plan does not publish", testRejectedPlanDoesNotPublish),
        runTest("Existing output remains unchanged", testExistingOutputIsPreserved),
        runTest("Empty patch plan rejected", testEmptyPlanRejected),
        runTest("Missing evidence does not publish", testMissingEvidenceDoesNotPublish),
        runTest("Mismatched evidence does not publish", testMismatchedEvidenceDoesNotPublish)
    };

    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); ++i)
    {
        if (results[i])
            ++passed;
        else
            ++failed;
    }

    std::cout << "\nPassed: " << passed
              << "\nFailed: " << failed << '\n';

    if (failed != 0)
        return 1;

    return 0;
}
