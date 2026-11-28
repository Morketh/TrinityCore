#pragma once

#include "platform/filesystem.hpp"

#include <cstdint>
#include <string>
#include <vector>

// Portable atomic-output facade.
//
// The public interface is unchanged for callers (pipeline, CLIs, tests);
// the platform-dependent work lives in the platform backend selected at
// compile time (platform/filesystem_posix.cpp or
// platform/filesystem_windows.cpp).
//
// Mapping policy: platform::FilesystemError::DestinationExists is
// reported to facade callers as AtomicOutputError::PublishFailed with
// the raw OS error preserved in `systemError` (EEXIST on POSIX,
// ERROR_ALREADY_EXISTS / ERROR_FILE_EXISTS on Windows). Backend-level
// tests that need the distinction call the platform interface directly.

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

    inline AtomicOutputError mapAtomicOutputError(
        platform::FilesystemError error)
    {
        switch (error)
        {
            case platform::FilesystemError::None:
                return AtomicOutputError::None;
            case platform::FilesystemError::EmptyPath:
                return AtomicOutputError::EmptyPath;
            case platform::FilesystemError::TemporaryFileCreationFailed:
                return AtomicOutputError::TemporaryFileCreationFailed;
            case platform::FilesystemError::PermissionChangeFailed:
                return AtomicOutputError::PermissionChangeFailed;
            case platform::FilesystemError::WriteFailed:
                return AtomicOutputError::WriteFailed;
            case platform::FilesystemError::SyncFailed:
                return AtomicOutputError::SyncFailed;
            case platform::FilesystemError::CloseFailed:
                return AtomicOutputError::CloseFailed;
            case platform::FilesystemError::PublishFailed:
                return AtomicOutputError::PublishFailed;
            case platform::FilesystemError::DestinationExists:
                return AtomicOutputError::PublishFailed;
        }

        return AtomicOutputError::PublishFailed;
    }

    // `outputMode` carries POSIX permission bits (for example 0644).
    // POSIX backends apply them; the Windows backend ignores them.
    inline bool writeFileAtomicallyNoReplace(
        const std::string& outputPath,
        const std::vector<uint8_t>& data,
        uint32_t outputMode,
        AtomicOutputError& error,
        int& systemError)
    {
        platform::FilesystemError backendError =
            platform::FilesystemError::None;

        const bool published = platform::writeFileAtomicallyNoReplace(
            outputPath,
            data,
            outputMode,
            backendError,
            systemError);

        error = mapAtomicOutputError(backendError);

        if (!published && backendError == platform::FilesystemError::None)
            error = AtomicOutputError::PublishFailed;

        return published;
    }
}
