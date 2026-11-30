#include "../patch_pipeline.hpp"
#include "pe_fixture.hpp"
#include "platform_test_utils.hpp"

#include <cerrno>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
    struct TestEnvironment
    {
        std::string directory;
        std::string outputPath;
        std::vector<uint8_t> input;
        client_patcher::PeImage image;
        std::vector<client_patcher::PatchOperation> operations;
        std::vector<client_patcher::PatchEvidence> evidence;

        bool initialize()
        {
            input = client_patcher::tests::makePeFixture(
                client_patcher::tests::validPe64Options());

            input[0x400] = 0x11;
            input[0x401] = 0x22;
            input[0x402] = 0x33;

            client_patcher::PeParseError parseError =
                client_patcher::PeParseError::None;

            if (!client_patcher::parsePeImage(
                    input, image, parseError))
                return false;

            operations.push_back(
                client_patcher::PatchOperation(
                    0x1000,
                    std::vector<uint8_t>{0x11, 0x22, 0x33},
                    std::vector<uint8_t>{0xAA, 0xBB, 0xCC},
                    "TEST-001",
                    "Synthetic pipeline test patch"));

            client_patcher::PatchEvidence record;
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
            directory = client_patcher::tests::makeTempDirectory(
                "bfa-patch-pipeline");

            if (directory.empty())
                return false;

            outputPath = directory + "/patched.exe";
            return true;
        }

        void cleanup()
        {
            if (!directory.empty())
                client_patcher::tests::removeDirectoryRecursive(
                    directory);
        }
    };

    bool fileExists(const std::string& path)
    {
        return client_patcher::tests::pathExists(path);
    }

    bool readFile(
        const std::string& path,
        std::vector<uint8_t>& data)
    {
        return client_patcher::tests::readFileBytes(path, data);
    }

    bool testSuccessfulPipeline()
    {
        TestEnvironment environment;

        if (!environment.initialize() ||
            !environment.createDirectory())
            return false;

        std::vector<uint8_t> workingData = environment.input;

        client_patcher::PatchPipelineReport report;
        client_patcher::PatchPipelineError pipelineError;
        client_patcher::PatchPlanError planError;
        client_patcher::PatchTargetError targetError;
        client_patcher::PatchEvidenceError evidenceError;
        client_patcher::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            client_patcher::buildPatchedExecutable(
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
            pipelineError == client_patcher::PatchPipelineError::None &&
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

        client_patcher::PatchPipelineReport report;
        client_patcher::PatchPipelineError pipelineError;
        client_patcher::PatchPlanError planError;
        client_patcher::PatchTargetError targetError;
        client_patcher::PatchEvidenceError evidenceError;
        client_patcher::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            client_patcher::buildPatchedExecutable(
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
                client_patcher::PatchPipelineError::PatchPlanRejected &&
            planError == client_patcher::PatchPlanError::PatchTargetRejected &&
            targetError == client_patcher::PatchTargetError::OriginalBytesMismatch &&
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

        client_patcher::PatchPipelineReport report;
        client_patcher::PatchPipelineError pipelineError;
        client_patcher::PatchPlanError planError;
        client_patcher::PatchTargetError targetError;
        client_patcher::PatchEvidenceError evidenceError;
        client_patcher::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            client_patcher::buildPatchedExecutable(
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
                client_patcher::PatchPipelineError::OutputWriteFailed &&
            outputError ==
                client_patcher::AtomicOutputError::PublishFailed &&
#ifdef _WIN32
            (systemError == ERROR_ALREADY_EXISTS ||
             systemError == ERROR_FILE_EXISTS) &&
#else
            systemError == EEXIST &&
#endif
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

        client_patcher::PatchPipelineReport report;
        client_patcher::PatchPipelineError pipelineError;
        client_patcher::PatchPlanError planError;
        client_patcher::PatchTargetError targetError;
        client_patcher::PatchEvidenceError evidenceError;
        client_patcher::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            client_patcher::buildPatchedExecutable(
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
                client_patcher::PatchPipelineError::EmptyPatchPlan &&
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

        client_patcher::PatchPipelineReport report;
        client_patcher::PatchPipelineError pipelineError;
        client_patcher::PatchPlanError planError;
        client_patcher::PatchTargetError targetError;
        client_patcher::PatchEvidenceError evidenceError;
        client_patcher::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            client_patcher::buildPatchedExecutable(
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
                client_patcher::PatchPipelineError::EvidenceRejected &&
            evidenceError ==
                client_patcher::PatchEvidenceError::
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

        client_patcher::PatchPipelineReport report;
        client_patcher::PatchPipelineError pipelineError;
        client_patcher::PatchPlanError planError;
        client_patcher::PatchTargetError targetError;
        client_patcher::PatchEvidenceError evidenceError;
        client_patcher::AtomicOutputError outputError;
        size_t failedOperationIndex = 0;
        size_t failedEvidenceIndex = 0;
        int systemError = 0;

        const bool success =
            client_patcher::buildPatchedExecutable(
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
                client_patcher::PatchPipelineError::EvidenceRejected &&
            evidenceError ==
                client_patcher::PatchEvidenceError::RvaMismatch &&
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
