#pragma once

#include "pe_image.hpp"

#include <cstdint>
#include <string>
#include <vector>
#include <openssl/evp.h>

namespace bfa_client_builder
{
    struct ExecutableIdentity
    {
        uint16_t machine;
        uint16_t sectionCount;
        uint32_t timestamp;
        uint16_t optionalHeaderMagic;
        uint64_t imageBase;
        uint32_t sectionAlignment;
        uint32_t fileAlignment;
        uint32_t imageSize;
        uint32_t headersSize;
        uint32_t peOffset;
    };

    enum class ExecutableIdentityError
    {
        None,
        MachineMismatch,
        SectionCountMismatch,
        TimestampMismatch,
        OptionalHeaderMagicMismatch,
        ImageBaseMismatch,
        SectionAlignmentMismatch,
        FileAlignmentMismatch,
        ImageSizeMismatch,
        HeadersSizeMismatch,
        PeOffsetMismatch
    };

    inline ExecutableIdentity bfa837Build35662Identity()
    {
        ExecutableIdentity identity = {};

        identity.machine = 0x8664;
        identity.sectionCount = 8;
        identity.timestamp = 1598309257;
        identity.optionalHeaderMagic = 0x020B;
        identity.imageBase = 0x140000000ULL;
        identity.sectionAlignment = 0x1000;
        identity.fileAlignment = 0x200;
        identity.imageSize = 0x2EFE000;
        identity.headersSize = 0x400;
        identity.peOffset = 0x168;

        return identity;
    }

    inline const char* executableIdentityErrorMessage(ExecutableIdentityError error)
    {
        switch (error)
        {
            case ExecutableIdentityError::None:
                return "No error";
            case ExecutableIdentityError::MachineMismatch:
                return "PE machine does not match expected executable";
            case ExecutableIdentityError::SectionCountMismatch:
                return "PE section count does not match expected executable";
            case ExecutableIdentityError::TimestampMismatch:
                return "PE timestamp does not match expected executable";
            case ExecutableIdentityError::OptionalHeaderMagicMismatch:
                return "PE optional-header magic does not match expected executable";
            case ExecutableIdentityError::ImageBaseMismatch:
                return "PE image base does not match expected executable";
            case ExecutableIdentityError::SectionAlignmentMismatch:
                return "PE section alignment does not match expected executable";
            case ExecutableIdentityError::FileAlignmentMismatch:
                return "PE file alignment does not match expected executable";
            case ExecutableIdentityError::ImageSizeMismatch:
                return "PE image size does not match expected executable";
            case ExecutableIdentityError::HeadersSizeMismatch:
                return "PE headers size does not match expected executable";
            case ExecutableIdentityError::PeOffsetMismatch:
                return "PE header offset does not match expected executable";
        }

        return "Unknown executable identity error";
    }

    inline bool validateExecutableIdentity(
        const PeImage& image,
        const ExecutableIdentity& expected,
        ExecutableIdentityError& error)
    {
        error = ExecutableIdentityError::None;

        if (image.machine != expected.machine)
        {
            error = ExecutableIdentityError::MachineMismatch;
            return false;
        }

        if (image.sectionCount != expected.sectionCount)
        {
            error = ExecutableIdentityError::SectionCountMismatch;
            return false;
        }

        if (image.timestamp != expected.timestamp)
        {
            error = ExecutableIdentityError::TimestampMismatch;
            return false;
        }

        if (image.optionalHeaderMagic != expected.optionalHeaderMagic)
        {
            error = ExecutableIdentityError::OptionalHeaderMagicMismatch;
            return false;
        }

        if (image.imageBase != expected.imageBase)
        {
            error = ExecutableIdentityError::ImageBaseMismatch;
            return false;
        }

        if (image.sectionAlignment != expected.sectionAlignment)
        {
            error = ExecutableIdentityError::SectionAlignmentMismatch;
            return false;
        }

        if (image.fileAlignment != expected.fileAlignment)
        {
            error = ExecutableIdentityError::FileAlignmentMismatch;
            return false;
        }

        if (image.imageSize != expected.imageSize)
        {
            error = ExecutableIdentityError::ImageSizeMismatch;
            return false;
        }

        if (image.headersSize != expected.headersSize)
        {
            error = ExecutableIdentityError::HeadersSizeMismatch;
            return false;
        }

        if (image.peOffset != expected.peOffset)
        {
            error = ExecutableIdentityError::PeOffsetMismatch;
            return false;
        }

        return true;
    }

    struct FileIdentity
    {
        uint64_t fileSize;
        std::string sha256;
    };

    enum class FileIdentityError
    {
        None,
        FileSizeMismatch,
        DigestFailure,
        Sha256Mismatch
    };

    inline FileIdentity bfa837Build35662FileIdentity()
    {
        FileIdentity identity = {};

        identity.fileSize = 45646824;
        identity.sha256 =
            "8177403a8708fe643478cf16f5e053fe969363eadb68a7243f77751fe725bcf9";

        return identity;
    }

    inline const char* fileIdentityErrorMessage(FileIdentityError error)
    {
        switch (error)
        {
            case FileIdentityError::None:
                return "No error";
            case FileIdentityError::FileSizeMismatch:
                return "Executable file size does not match expected identity";
            case FileIdentityError::DigestFailure:
                return "SHA-256 digest computation failed";
            case FileIdentityError::Sha256Mismatch:
                return "Executable SHA-256 does not match expected identity";
        }

        return "Unknown file identity error";
    }

    inline bool computeSha256Hex(
        const std::vector<uint8_t>& data,
        std::string& digestHex)
    {
        digestHex.clear();

        unsigned char digest[EVP_MAX_MD_SIZE] = {};
        unsigned int digestLength = 0;

        const void* input = nullptr;
        if (data.empty())
        {
            input = "";
        }
        else
        {
            input = data.data();
        }

        const int result = EVP_Digest(
            input,
            data.size(),
            digest,
            &digestLength,
            EVP_sha256(),
            nullptr);

        if (result != 1 || digestLength != 32)
        {
            return false;
        }

        static const char hexDigits[] = "0123456789abcdef";

        std::string pending;
        pending.reserve(digestLength * 2);

        for (unsigned int i = 0; i < digestLength; ++i)
        {
            pending.push_back(hexDigits[digest[i] >> 4]);
            pending.push_back(hexDigits[digest[i] & 0x0F]);
        }

        digestHex.swap(pending);
        return true;
    }

    inline bool validateFileIdentity(
        const std::vector<uint8_t>& data,
        const FileIdentity& expected,
        FileIdentityError& error)
    {
        error = FileIdentityError::None;

        if (data.size() != expected.fileSize)
        {
            error = FileIdentityError::FileSizeMismatch;
            return false;
        }

        std::string actualDigest;
        if (!computeSha256Hex(data, actualDigest))
        {
            error = FileIdentityError::DigestFailure;
            return false;
        }

        if (actualDigest != expected.sha256)
        {
            error = FileIdentityError::Sha256Mismatch;
            return false;
        }

        return true;
    }


    inline bool validateExecutableInput(
        const std::vector<uint8_t>& data,
        const PeImage& image,
        const ExecutableIdentity& expectedPe,
        const FileIdentity& expectedFile,
        ExecutableIdentityError& peError,
        FileIdentityError& fileError)
    {
        peError = ExecutableIdentityError::None;
        fileError = FileIdentityError::None;

        if (!validateExecutableIdentity(image, expectedPe, peError))
        {
            return false;
        }

        if (!validateFileIdentity(data, expectedFile, fileError))
        {
            return false;
        }

        return true;
    }

}
