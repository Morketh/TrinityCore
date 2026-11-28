#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Shared filesystem backend interface for the BFA client builder.
//
// Exactly one platform implementation is compiled into a binary:
//   - filesystem_posix.cpp   (Linux / POSIX, guarded by #ifndef _WIN32)
//   - filesystem_windows.cpp (native Win32 API, guarded by #ifdef _WIN32)
//
// Both implementations provide identical semantics:
//   - the temporary file is created in the destination directory;
//   - all supplied bytes are written (partial writes are handled);
//   - contents are synchronized to stable storage before publication;
//   - publication is atomic and never replaces an existing destination;
//   - the temporary file is removed on every failure path;
//   - failures report a platform-independent error plus the raw OS error.
//
// No WSL, Cygwin, MSYS, or other POSIX compatibility layer is used on
// Windows.

namespace bfa_client_builder
{
    namespace platform
    {
        enum class FilesystemError
        {
            None,
            EmptyPath,
            TemporaryFileCreationFailed,
            PermissionChangeFailed,
            WriteFailed,
            SyncFailed,
            CloseFailed,
            PublishFailed,
            DestinationExists
        };

        inline const char* filesystemErrorMessage(FilesystemError error)
        {
            switch (error)
            {
                case FilesystemError::None:
                    return "No error";
                case FilesystemError::EmptyPath:
                    return "Output path is empty";
                case FilesystemError::TemporaryFileCreationFailed:
                    return "Could not create temporary output file";
                case FilesystemError::PermissionChangeFailed:
                    return "Could not set output file permissions";
                case FilesystemError::WriteFailed:
                    return "Could not write complete output";
                case FilesystemError::SyncFailed:
                    return "Could not synchronize output file";
                case FilesystemError::CloseFailed:
                    return "Could not close output file";
                case FilesystemError::PublishFailed:
                    return "Could not publish output file";
                case FilesystemError::DestinationExists:
                    return "Destination already exists";
            }

            return "Unknown filesystem error";
        }

        // Atomically publish `data` at `outputPath` without replacing an
        // existing file.
        //
        // `modeBits` carries POSIX permission bits (for example 0644).
        // POSIX backends apply them to the published file; the Windows
        // backend ignores them because destination files inherit the
        // directory ACL. File permissions are deliberately excluded from
        // cross-platform output determinism comparisons.
        //
        // On failure, `error` receives the platform-independent reason
        // and `systemError` receives the underlying OS error (errno on
        // POSIX, GetLastError() on Windows) for diagnostics.
        bool writeFileAtomicallyNoReplace(
            const std::string& outputPath,
            const std::vector<uint8_t>& data,
            uint32_t modeBits,
            FilesystemError& error,
            int& systemError);
    }
}
