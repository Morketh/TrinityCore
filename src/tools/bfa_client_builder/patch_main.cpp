#include "executable_input.hpp"
#include "patch_catalog.hpp"
#include "patch_pipeline.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    using namespace bfa_client_builder;

    void printUsage(const char* executable)
    {
        std::cerr
            << "Usage: " << executable
            << " <input-BFA-8.3.7-build-35662.exe>"
            << " <output.exe>\n";
    }

    void printInputFailure(
        ExecutableInputError error,
        PeParseError parseError,
        ExecutableIdentityError peIdentityError,
        FileIdentityError fileIdentityError)
    {
        std::cerr << "Input validation: REJECTED\n";
        std::cerr << "Input error: "
                  << executableInputErrorMessage(error) << '\n';

        if (error == ExecutableInputError::PeParseFailed)
        {
            std::cerr << "PE detail: "
                      << peParseErrorMessage(parseError) << '\n';
        }

        if (error == ExecutableInputError::PeIdentityRejected)
        {
            std::cerr << "PE identity detail: "
                      << executableIdentityErrorMessage(peIdentityError)
                      << '\n';
        }

        if (error == ExecutableInputError::FileIdentityRejected)
        {
            std::cerr << "File identity detail: "
                      << fileIdentityErrorMessage(fileIdentityError)
                      << '\n';
        }
    }

    void printPipelineFailure(
        PatchPipelineError pipelineError,
        size_t failedOperationIndex,
        PatchPlanError planError,
        PatchTargetError targetError,
        PatchEvidenceError evidenceError,
        size_t failedEvidenceIndex,
        AtomicOutputError outputError,
        int systemError)
    {
        std::cerr << "Patch pipeline: FAILED\n";
        std::cerr << "Pipeline error: "
                  << patchPipelineErrorMessage(pipelineError) << '\n';

        if (pipelineError == PatchPipelineError::PatchPlanRejected)
        {
            std::cerr << "Plan detail: "
                      << patchPlanErrorMessage(planError) << '\n';

            std::cerr << "Target detail: "
                      << patchTargetErrorMessage(targetError) << '\n';

            if (failedOperationIndex != static_cast<size_t>(-1))
            {
                std::cerr << "Failed operation index: "
                          << failedOperationIndex << '\n';
            }
        }

        if (pipelineError == PatchPipelineError::EvidenceRejected)
        {
            std::cerr << "Evidence detail: "
                      << patchEvidenceErrorMessage(evidenceError) << '\n';

            if (failedEvidenceIndex != static_cast<size_t>(-1))
            {
                std::cerr << "Failed evidence index: "
                          << failedEvidenceIndex << '\n';
            }
        }

        if (pipelineError == PatchPipelineError::OutputWriteFailed)
        {
            std::cerr << "Output detail: "
                      << atomicOutputErrorMessage(outputError) << '\n';

            if (systemError != 0)
            {
                std::cerr << "System error: "
                          << systemError << '\n';
            }
        }
    }

    std::string jsonEscape(const std::string& text)
    {
        std::string escaped;
        escaped.reserve(text.size() + 8);

        for (size_t i = 0; i < text.size(); ++i)
        {
            const char character = text[i];

            if (character == '"' || character == '\\')
            {
                escaped.push_back('\\');
                escaped.push_back(character);
                continue;
            }

            if (character == '\n')
            {
                escaped.append("\\n");
                continue;
            }

            if (character == '\r')
            {
                escaped.append("\\r");
                continue;
            }

            if (character == '\t')
            {
                escaped.append("\\t");
                continue;
            }

            escaped.push_back(character);
        }

        return escaped;
    }

    std::string hexValue(uint64_t value)
    {
        std::stringstream stream;
        stream << "0x" << std::hex << value;
        return stream.str();
    }

    void printBuildManifest(
        const std::string& inputPath,
        const FileIdentity& inputFile,
        const std::string& outputPath,
        const PatchPipelineReport& report,
        const std::vector<PatchEvidence>& evidence)
    {
        std::cout << "MANIFEST-BEGIN\n";
        std::cout << "{\n";
        std::cout << "  \"manifest_version\": 1,\n";
        std::cout << "  \"target\": \"BFA 8.3.7 build 35662\",\n";
        std::cout << "  \"input\": {\n";
        std::cout << "    \"path\": \"" << jsonEscape(inputPath)
                  << "\",\n";
        std::cout << "    \"size\": " << inputFile.fileSize << ",\n";
        std::cout << "    \"sha256\": \""
                  << jsonEscape(inputFile.sha256) << "\"\n";
        std::cout << "  },\n";
        std::cout << "  \"output\": {\n";
        std::cout << "    \"path\": \"" << jsonEscape(outputPath)
                  << "\",\n";
        std::cout << "    \"size\": " << report.outputSize << ",\n";
        std::cout << "    \"sha256\": \""
                  << jsonEscape(report.outputSha256) << "\",\n";

        if (report.verifiedOnDisk)
            std::cout << "    \"verified_on_disk\": true\n";
        else
            std::cout << "    \"verified_on_disk\": false\n";

        std::cout << "  },\n";
        std::cout << "  \"patches\": [\n";

        for (size_t i = 0; i < report.appliedPatches.size(); ++i)
        {
            const AppliedPatch& patch = report.appliedPatches[i];

            std::cout << "    {\n";
            std::cout << "      \"patch_id\": \""
                      << jsonEscape(patch.patchId) << "\",\n";
            std::cout << "      \"rva\": \""
                      << hexValue(patch.rva) << "\",\n";
            std::cout << "      \"file_offset\": \""
                      << hexValue(patch.fileOffset) << "\",\n";
            std::cout << "      \"description\": \""
                      << jsonEscape(patch.description) << "\"";

            if (i < evidence.size())
            {
                std::cout << ",\n";
                std::cout << "      \"evidence_source\": \""
                          << jsonEscape(evidence[i].source) << "\",\n";
                std::cout << "      \"evidence_observation\": \""
                          << jsonEscape(evidence[i].observation)
                          << "\"\n";
            }
            else
            {
                std::cout << "\n";
            }

            if (i + 1 < report.appliedPatches.size())
                std::cout << "    },\n";
            else
                std::cout << "    }\n";
        }

        std::cout << "  ]\n";
        std::cout << "}\n";
        std::cout << "MANIFEST-END\n";
    }
}

int main(int argc, char** argv)
{
    using namespace bfa_client_builder;

    if (argc != 3)
    {
        printUsage(argv[0]);
        return 2;
    }

    const std::string inputPath(argv[1]);
    const std::string outputPath(argv[2]);

    if (inputPath.empty() || outputPath.empty())
    {
        printUsage(argv[0]);
        return 2;
    }

    const ExecutableIdentity expectedPe =
        bfa837Build35662Identity();

    const FileIdentity expectedFile =
        bfa837Build35662FileIdentity();

    std::vector<uint8_t> workingData;
    PeImage image;

    ExecutableInputError inputError = ExecutableInputError::None;
    PeParseError parseError = PeParseError::None;
    ExecutableIdentityError peIdentityError =
        ExecutableIdentityError::None;
    FileIdentityError fileIdentityError = FileIdentityError::None;

    if (!loadAndValidateExecutableInput(
            inputPath,
            expectedPe,
            expectedFile,
            workingData,
            image,
            inputError,
            parseError,
            peIdentityError,
            fileIdentityError))
    {
        printInputFailure(
            inputError,
            parseError,
            peIdentityError,
            fileIdentityError);

        return 1;
    }

    std::cout << "Input validation: PASS\n";
    std::cout << "Build: BFA 8.3.7 / 35662\n";
    std::cout << "Input: " << inputPath << '\n';
    std::cout << "Input size: " << workingData.size() << " bytes\n";
    std::cout << "Input SHA-256: " << expectedFile.sha256 << '\n';

    const std::vector<PatchOperation> operations =
        verifiedPatchCatalog();

    const std::vector<PatchEvidence> evidence =
        verifiedPatchEvidenceCatalog();

    std::cout << "Catalog operations: "
              << operations.size() << '\n';
    std::cout << "Catalog evidence records: "
              << evidence.size() << '\n';

    PatchPipelineReport report;
    PatchPipelineError pipelineError = PatchPipelineError::None;
    PatchPlanError planError = PatchPlanError::None;
    PatchTargetError targetError = PatchTargetError::None;
    PatchEvidenceError evidenceError = PatchEvidenceError::None;
    AtomicOutputError outputError = AtomicOutputError::None;

    size_t failedOperationIndex = static_cast<size_t>(-1);
    size_t failedEvidenceIndex = static_cast<size_t>(-1);
    int systemError = 0;

    if (!buildPatchedExecutable(
            workingData,
            image,
            operations,
            evidence,
            outputPath,
            0755,
            report,
            pipelineError,
            failedOperationIndex,
            planError,
            targetError,
            evidenceError,
            failedEvidenceIndex,
            outputError,
            systemError))
    {
        printPipelineFailure(
            pipelineError,
            failedOperationIndex,
            planError,
            targetError,
            evidenceError,
            failedEvidenceIndex,
            outputError,
            systemError);

        return 1;
    }

    std::cout << "Patch pipeline: PASS\n";
    std::cout << "Output: " << outputPath << '\n';
    std::cout << "Output size: " << report.outputSize << " bytes\n";
    std::cout << "Output SHA-256: " << report.outputSha256 << '\n';
    std::cout << "On-disk verification: PASS\n";
    std::cout << "Applied operations:\n";

    for (size_t i = 0; i < report.appliedPatches.size(); ++i)
    {
        const AppliedPatch& patch = report.appliedPatches[i];

        std::cout << "  " << patch.patchId
                  << " | RVA 0x" << std::hex << patch.rva
                  << " | file offset 0x" << patch.fileOffset
                  << std::dec
                  << " | " << patch.description << '\n';
    }

    printBuildManifest(
        inputPath,
        expectedFile,
        outputPath,
        report,
        evidence);

    return 0;
}
