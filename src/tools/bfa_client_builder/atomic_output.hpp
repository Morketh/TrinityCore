#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <limits>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace bfa_client_builder
{
    enum class AtomicOutputError
    {
        None,
        EmptyPath,
        TemporaryFileCreationFailed,
        PermissionChangeFailed,
        WriteFailed,
        SyncFailed,
        CloseFailed,
        PublishFailed
    };

    inline const char* atomicOutputErrorMessage(AtomicOutputError error)
    {
        switch (error)
        {
            case AtomicOutputError::None:
                return "No error";
            case AtomicOutputError::EmptyPath:
                return "Output path is empty";
            case AtomicOutputError::TemporaryFileCreationFailed:
                return "Could not create temporary output file";
            case AtomicOutputError::PermissionChangeFailed:
                return "Could not set output file permissions";
            case AtomicOutputError::WriteFailed:
                return "Could not write complete output";
            case AtomicOutputError::SyncFailed:
                return "Could not synchronize output file";
            case AtomicOutputError::CloseFailed:
                return "Could not close output file";
            case AtomicOutputError::PublishFailed:
                return "Could not publish output without replacing an existing file";
        }

        return "Unknown atomic output error";
    }

    inline bool writeFileAtomicallyNoReplace(
        const std::string& outputPath,
        const std::vector<uint8_t>& data,
        mode_t outputMode,
        AtomicOutputError& error,
        int& systemError)
    {
        error = AtomicOutputError::None;
        systemError = 0;

        if (outputPath.empty())
        {
            error = AtomicOutputError::EmptyPath;
            return false;
        }

        std::string temporaryPath = outputPath + ".tmp.XXXXXX";
        std::vector<char> temporaryName(
            temporaryPath.begin(), temporaryPath.end());
        temporaryName.push_back('\0');

        const int descriptor = mkstemp(temporaryName.data());

        if (descriptor < 0)
        {
            error = AtomicOutputError::TemporaryFileCreationFailed;
            systemError = errno;
            return false;
        }

        temporaryPath.assign(temporaryName.data());

        bool descriptorOpen = true;
        bool success = false;

        if (fchmod(descriptor, outputMode) != 0)
        {
            error = AtomicOutputError::PermissionChangeFailed;
            systemError = errno;
        }
        else
        {
            size_t written = 0;

            while (written < data.size())
            {
                size_t remaining = data.size() - written;
                const size_t maximumWrite =
                    static_cast<size_t>(
                        (std::numeric_limits<ssize_t>::max)());

                if (remaining > maximumWrite)
                    remaining = maximumWrite;

                const ssize_t result = write(
                    descriptor,
                    data.data() + written,
                    remaining);

                if (result < 0)
                {
                    if (errno == EINTR)
                        continue;

                    error = AtomicOutputError::WriteFailed;
                    systemError = errno;
                    break;
                }

                if (result == 0)
                {
                    error = AtomicOutputError::WriteFailed;
                    systemError = EIO;
                    break;
                }

                written += static_cast<size_t>(result);
            }

            if (error == AtomicOutputError::None)
            {
                if (fsync(descriptor) != 0)
                {
                    error = AtomicOutputError::SyncFailed;
                    systemError = errno;
                }
            }
        }

        if (close(descriptor) != 0)
        {
            if (error == AtomicOutputError::None)
            {
                error = AtomicOutputError::CloseFailed;
                systemError = errno;
            }
        }

        descriptorOpen = false;

        if (error == AtomicOutputError::None)
        {
            if (link(temporaryPath.c_str(), outputPath.c_str()) != 0)
            {
                error = AtomicOutputError::PublishFailed;
                systemError = errno;
            }
            else
            {
                success = true;
            }
        }

        if (descriptorOpen)
            close(descriptor);

        unlink(temporaryPath.c_str());

        return success;
    }
}