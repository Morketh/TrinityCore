#pragma once

#include "executable_identity.hpp"

#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    enum class ExecutableInputError
    {
        None,
        OpenFailed,
        SizeUnavailable,
        FileSizeMismatch,
        FileTooLarge,
        ReadFailed,
        FileChangedDuringRead,
        PeParseFailed,
        PeIdentityRejected,
        FileIdentityRejected
    };

    inline const char* executableInputErrorMessage(ExecutableInputError error)
    {
        switch (error)
        {
            case ExecutableInputError::None:
                return "No error";
            case ExecutableInputError::OpenFailed:
                return "Could not open executable input";
            case ExecutableInputError::SizeUnavailable:
                return "Could not determine executable input size";
            case ExecutableInputError::FileSizeMismatch:
                return "Executable input size does not match expected size";
            case ExecutableInputError::FileTooLarge:
                return "Executable input exceeds supported in-memory size";
            case ExecutableInputError::ReadFailed:
                return "Could not read complete executable input";
            case ExecutableInputError::FileChangedDuringRead:
                return "Executable input changed while being read";
            case ExecutableInputError::PeParseFailed:
                return "Executable input PE parsing failed";
            case ExecutableInputError::PeIdentityRejected:
                return "Executable input PE identity rejected";
            case ExecutableInputError::FileIdentityRejected:
                return "Executable input file identity rejected";
        }

        return "Unknown executable input error";
    }

    inline bool loadAndValidateExecutableInput(
        const std::string& path,
        const ExecutableIdentity& expectedPe,
        const FileIdentity& expectedFile,
        std::vector<uint8_t>& data,
        PeImage& image,
        ExecutableInputError& error,
        PeParseError& parseError,
        ExecutableIdentityError& peIdentityError,
        FileIdentityError& fileIdentityError)
    {
        data.clear();
        image = PeImage();
        error = ExecutableInputError::None;
        parseError = PeParseError::None;
        peIdentityError = ExecutableIdentityError::None;
        fileIdentityError = FileIdentityError::None;

        std::ifstream input(path.c_str(), std::ios::binary);
        if (!input)
        {
            error = ExecutableInputError::OpenFailed;
            return false;
        }

        input.seekg(0, std::ios::end);
        const std::streampos endPosition = input.tellg();

        if (!input || endPosition < std::streampos(0))
        {
            error = ExecutableInputError::SizeUnavailable;
            return false;
        }

        const uint64_t actualSize = static_cast<uint64_t>(endPosition);

        if (actualSize != expectedFile.fileSize)
        {
            error = ExecutableInputError::FileSizeMismatch;
            return false;
        }

        if (actualSize > static_cast<uint64_t>(
                (std::numeric_limits<size_t>::max)()) ||
            actualSize > static_cast<uint64_t>(
                (std::numeric_limits<std::streamsize>::max)()))
        {
            error = ExecutableInputError::FileTooLarge;
            return false;
        }

        input.seekg(0, std::ios::beg);
        if (!input)
        {
            error = ExecutableInputError::ReadFailed;
            return false;
        }

        std::vector<uint8_t> pendingData(
            static_cast<size_t>(actualSize), 0);

        if (!pendingData.empty())
        {
            input.read(
                reinterpret_cast<char*>(pendingData.data()),
                static_cast<std::streamsize>(pendingData.size()));

            if (!input ||
                input.gcount() != static_cast<std::streamsize>(pendingData.size()))
            {
                error = ExecutableInputError::ReadFailed;
                return false;
            }
        }

        char extraByte = 0;
        input.read(&extraByte, 1);

        if (input.gcount() != 0)
        {
            error = ExecutableInputError::FileChangedDuringRead;
            return false;
        }

        if (input.bad())
        {
            error = ExecutableInputError::ReadFailed;
            return false;
        }

        if (!parsePeImage(pendingData, image, parseError))
        {
            error = ExecutableInputError::PeParseFailed;
            return false;
        }

        if (!validateExecutableIdentity(
                image,
                expectedPe,
                peIdentityError))
        {
            error = ExecutableInputError::PeIdentityRejected;
            return false;
        }

        if (!validateFileIdentity(
                pendingData,
                expectedFile,
                fileIdentityError))
        {
            error = ExecutableInputError::FileIdentityRejected;
            return false;
        }

        data.swap(pendingData);
        return true;
    }
}
