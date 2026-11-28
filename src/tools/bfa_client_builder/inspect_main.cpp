#include "executable_input.hpp"

#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    void printUsage(const char* executable)
    {
        std::cerr << "Usage: " << executable << " <BFA-8.3.7-build-35662.exe>\n";
    }

    void printFailure(
        bfa_client_builder::ExecutableInputError error,
        bfa_client_builder::PeParseError parseError,
        bfa_client_builder::ExecutableIdentityError peIdentityError,
        bfa_client_builder::FileIdentityError fileIdentityError)
    {
        using namespace bfa_client_builder;

        std::cerr << "Validation: REJECTED\n";
        std::cerr << "Input error: " << executableInputErrorMessage(error) << '\n';

        if (error == ExecutableInputError::PeParseFailed)
        {
            std::cerr << "PE parse detail: "
                      << peParseErrorMessage(parseError) << '\n';
        }

        if (error == ExecutableInputError::PeIdentityRejected)
        {
            std::cerr << "PE identity detail: "
                      << executableIdentityErrorMessage(peIdentityError) << '\n';
        }

        if (error == ExecutableInputError::FileIdentityRejected)
        {
            std::cerr << "File identity detail: "
                      << fileIdentityErrorMessage(fileIdentityError) << '\n';
        }
    }

    void printReport(
        const std::string& path,
        const std::vector<uint8_t>& data,
        const bfa_client_builder::PeImage& image,
        const bfa_client_builder::FileIdentity& fileIdentity)
    {
        using namespace bfa_client_builder;

        std::cout << "Validation: PASS\n";
        std::cout << "Build: BFA 8.3.7 / 35662\n";
        std::cout << "Input: " << path << '\n';
        std::cout << "File size: " << data.size() << " bytes\n";
        std::cout << "SHA-256: " << fileIdentity.sha256 << '\n';

        std::cout << "\nPE metadata\n";
        std::cout << "Machine: 0x"
                  << std::hex << std::uppercase << image.machine << '\n';
        std::cout << "Sections: " << std::dec << image.sectionCount << '\n';
        std::cout << "Timestamp: " << image.timestamp << '\n';
        std::cout << "Optional header magic: 0x"
                  << std::hex << image.optionalHeaderMagic << '\n';
        std::cout << "Image base: 0x" << image.imageBase << '\n';
        std::cout << "Section alignment: 0x" << image.sectionAlignment << '\n';
        std::cout << "File alignment: 0x" << image.fileAlignment << '\n';
        std::cout << "Image size: 0x" << image.imageSize << '\n';
        std::cout << "Headers size: 0x" << image.headersSize << '\n';
        std::cout << "PE offset: 0x" << image.peOffset << '\n';

        std::cout << "\nSections\n";
        std::cout << std::left
                  << std::setw(12) << "Name"
                  << std::right
                  << std::setw(12) << "RVA"
                  << std::setw(14) << "VirtualSize"
                  << std::setw(14) << "RawOffset"
                  << std::setw(14) << "RawSize"
                  << '\n';

        for (std::vector<PeSection>::const_iterator section =
                 image.sections.begin();
             section != image.sections.end();
             ++section)
        {
            std::cout << std::left
                      << std::setw(12) << section->name
                      << std::right
                      << "0x" << std::hex << std::setw(8)
                      << section->virtualAddress
                      << " 0x" << std::setw(8) << section->virtualSize
                      << " 0x" << std::setw(8) << section->rawOffset
                      << " 0x" << std::setw(8) << section->rawSize
                      << '\n';
        }

        std::cout << std::dec;
    }
}

int main(int argc, char** argv)
{
    using namespace bfa_client_builder;

    if (argc != 2)
    {
        printUsage(argv[0]);
        return 2;
    }

    const ExecutableIdentity expectedPe = bfa837Build35662Identity();
    const FileIdentity expectedFile = bfa837Build35662FileIdentity();

    std::vector<uint8_t> data;
    PeImage image;

    ExecutableInputError inputError = ExecutableInputError::None;
    PeParseError parseError = PeParseError::None;
    ExecutableIdentityError peIdentityError =
        ExecutableIdentityError::None;
    FileIdentityError fileIdentityError = FileIdentityError::None;

    const bool accepted = loadAndValidateExecutableInput(
        argv[1],
        expectedPe,
        expectedFile,
        data,
        image,
        inputError,
        parseError,
        peIdentityError,
        fileIdentityError);

    if (!accepted)
    {
        printFailure(
            inputError,
            parseError,
            peIdentityError,
            fileIdentityError);
        return 1;
    }

    printReport(argv[1], data, image, expectedFile);
    return 0;
}