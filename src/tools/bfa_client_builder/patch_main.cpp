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

    void printUsage(std::ostream& out, const char* executable)
    {
        out
            << "Usage: " << executable << " --in <input> --out <output>"
            << " --server <ip[:port]>\n"
            << "\n"
            << "Patch a BFA 8.3.7 build 35662 executable and redirect the\n"
            << "NGDP versions/cdns discovery endpoints to a CDN you control.\n"
            << "\n"
            << "Options:\n"
            << "  --in PATH      prepared BFA 35662 executable (required)\n"
            << "  --out PATH     output executable; must not exist (required)\n"
            << "  --server ADDR  CDN IPv4 address or hostname, optionally\n"
            << "                 followed by :port (required; max 17 chars;\n"
            << "                 omitted port means HTTP port 80)\n"
            << "  -h, --help     show this help and exit\n"
            << "\n"
            << "The server address is supplied at runtime and is never stored\n"
            << "in the builder source, catalog, or tests.\n";
    }

    struct CommandLineOptions
    {
        std::string inputPath;
        std::string outputPath;
        std::string server;
        bool help;

        CommandLineOptions()
            : help(false)
        {
        }
    };

    enum class CommandLineResult
    {
        Ok,
        HelpRequested,
        Invalid
    };

    CommandLineResult parseCommandLine(
        int argc,
        char** argv,
        CommandLineOptions& optionsOut,
        std::string& errorOut)
    {
        optionsOut = CommandLineOptions();
        errorOut.clear();

        bool seenInput = false;
        bool seenOutput = false;
        bool seenServer = false;

        for (int i = 1; i < argc; ++i)
        {
            const std::string argument(argv[i]);

            if (argument == "-h" || argument == "--help")
            {
                optionsOut.help = true;
                return CommandLineResult::HelpRequested;
            }

            std::string name = argument;
            std::string value;
            bool hasInlineValue = false;

            const size_t equals = argument.find('=');

            if (equals != std::string::npos)
            {
                name = argument.substr(0, equals);
                value = argument.substr(equals + 1);
                hasInlineValue = true;
            }

            if (name != "--in" && name != "--out" && name != "--server")
            {
                errorOut = "unknown argument: " + argument;
                return CommandLineResult::Invalid;
            }

            if (!hasInlineValue)
            {
                if (i + 1 >= argc)
                {
                    errorOut = "missing value for " + name;
                    return CommandLineResult::Invalid;
                }

                value = argv[++i];
            }

            if (value.empty())
            {
                errorOut = "empty value for " + name;
                return CommandLineResult::Invalid;
            }

            if (name == "--in")
            {
                if (seenInput)
                {
                    errorOut = "--in may be specified only once";
                    return CommandLineResult::Invalid;
                }

                seenInput = true;
                optionsOut.inputPath = value;
            }
            else if (name == "--out")
            {
                if (seenOutput)
                {
                    errorOut = "--out may be specified only once";
                    return CommandLineResult::Invalid;
                }

                seenOutput = true;
                optionsOut.outputPath = value;
            }
            else
            {
                if (seenServer)
                {
                    errorOut = "--server may be specified only once";
                    return CommandLineResult::Invalid;
                }

                seenServer = true;
                optionsOut.server = value;
            }
        }

        if (!seenInput)
        {
            errorOut = "--in is required";
            return CommandLineResult::Invalid;
        }

        if (!seenOutput)
        {
            errorOut = "--out is required";
            return CommandLineResult::Invalid;
        }

        if (!seenServer)
        {
            errorOut = "--server is required";
            return CommandLineResult::Invalid;
        }

        return CommandLineResult::Ok;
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
        const std::string& cdnServer,
        const PatchPipelineReport& report,
        const std::vector<PatchEvidence>& evidence)
    {
        std::cout << "MANIFEST-BEGIN\n";
        std::cout << "{\n";
        std::cout << "  \"manifest_version\": 1,\n";
        std::cout << "  \"target\": \"BFA 8.3.7 build 35662\",\n";
        std::cout << "  \"cdn_server\": \"" << jsonEscape(cdnServer)
                  << "\",\n";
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

    CommandLineOptions options;
    std::string argumentError;

    const CommandLineResult commandLine = parseCommandLine(
        argc, argv, options, argumentError);

    if (commandLine == CommandLineResult::HelpRequested)
    {
        printUsage(std::cout, argv[0]);
        return 0;
    }

    if (commandLine == CommandLineResult::Invalid)
    {
        std::cerr << "Command line: REJECTED\n";
        std::cerr << "Argument error: " << argumentError << '\n';
        printUsage(std::cerr, argv[0]);
        return 2;
    }

    std::string serverError;

    if (!validateCdnServer(options.server, serverError))
    {
        std::cerr << "Command line: REJECTED\n";
        std::cerr << "Server error: " << serverError << '\n';
        printUsage(std::cerr, argv[0]);
        return 2;
    }

    const std::string inputPath = options.inputPath;
    const std::string outputPath = options.outputPath;
    const std::string cdnAuthority = options.server;
    const std::string cdnEndpoint =
        normalizedCdnServerEndpoint(options.server);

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
    std::cout << "CDN server: " << cdnEndpoint << '\n';
    std::cout << "Input: " << inputPath << '\n';
    std::cout << "Input size: " << workingData.size() << " bytes\n";
    std::cout << "Input SHA-256: " << expectedFile.sha256 << '\n';

    const std::vector<PatchOperation> operations =
        verifiedPatchCatalog(cdnAuthority);

    const std::vector<PatchEvidence> evidence =
        verifiedPatchEvidenceCatalog(cdnAuthority);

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
        cdnEndpoint,
        report,
        evidence);

    return 0;
}
