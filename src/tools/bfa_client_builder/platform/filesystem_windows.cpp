// Native Windows filesystem backend for the BFA client builder.
//
// Uses only the Win32 API — no WSL, Cygwin, MSYS, or POSIX emulation.
//
// Guarantees:
//   - the temporary file is created with GetTempFileNameW() in the
//     destination directory; the name reservation is atomic, so two
//     concurrent publishers never share a temporary file;
//   - complete writes: the WriteFile loop repeats until every supplied
//     byte is written;
//   - FlushFileBuffers() before close, so published contents reach
//     stable storage;
//   - publication uses MoveFileExW() WITHOUT MOVEFILE_REPLACE_EXISTING.
//     That call is implemented on NtSetInformationFile with
//     FileRenameInformation and ReplaceIfExists = FALSE: the
//     existence check and the rename are performed as one atomic
//     kernel/NTFS operation. An existing destination therefore fails
//     the move with ERROR_ALREADY_EXISTS — there is no
//     check-then-rename race window. MOVEFILE_COPY_ALLOWED is
//     deliberately NOT passed: a cross-volume fallback copy would be
//     non-atomic, so such a misconfiguration fails loudly instead.
//     Because the temporary file lives in the destination directory,
//     publication is always a same-volume rename;
//   - the temporary file is deleted on every failure path;
//   - `modeBits` is ignored: Windows files inherit the destination
//     directory ACL and have no POSIX permission equivalent.
//
// Error reporting: `systemError` receives GetLastError() for Win32
// failures, and ERROR_ALREADY_EXISTS / ERROR_FILE_EXISTS are mapped to
// FilesystemError::DestinationExists.

#include "filesystem.hpp"

#ifdef _WIN32

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace bfa_client_builder
{
    namespace platform
    {
        namespace
        {
            bool toWidePath(
                const std::string& path,
                std::wstring& widePath)
            {
                if (path.empty())
                    return false;

                const int required = MultiByteToWideChar(
                    CP_UTF8,
                    0,
                    path.c_str(),
                    static_cast<int>(path.size()),
                    nullptr,
                    0);

                if (required <= 0)
                    return false;

                widePath.assign(static_cast<size_t>(required), L'\0');

                const int converted = MultiByteToWideChar(
                    CP_UTF8,
                    0,
                    path.c_str(),
                    static_cast<int>(path.size()),
                    &widePath[0],
                    required);

                if (converted != required)
                {
                    widePath.clear();
                    return false;
                }

                return true;
            }

            std::wstring directoryOf(const std::wstring& path)
            {
                size_t separator = path.size();

                while (separator > 0)
                {
                    const wchar_t character = path[separator - 1];

                    if (character == L'\\' || character == L'/')
                        break;

                    --separator;
                }

                if (separator == 0)
                    return L".";

                // Keep the separator position but drop a trailing drive
                // separator ("C:\") so GetTempFileNameW receives "C:\"
                // unchanged while "dir\file" becomes "dir".
                if (separator > 1)
                    return path.substr(0, separator);

                return path.substr(0, separator + 1);
            }

            void reportWin32Error(
                FilesystemError error,
                int& systemError)
            {
                systemError = static_cast<int>(GetLastError());
                (void)error;
            }
        }

        bool writeFileAtomicallyNoReplace(
            const std::string& outputPath,
            const std::vector<uint8_t>& data,
            uint32_t modeBits,
            FilesystemError& error,
            int& systemError)
        {
            // Windows has no POSIX permission bits; the destination
            // inherits its directory ACL.
            (void)modeBits;

            error = FilesystemError::None;
            systemError = 0;

            if (outputPath.empty())
            {
                error = FilesystemError::EmptyPath;
                return false;
            }

            std::wstring wideOutput;

            if (!toWidePath(outputPath, wideOutput))
            {
                error = FilesystemError::EmptyPath;
                systemError = ERROR_INVALID_NAME;
                return false;
            }

            const std::wstring directory = directoryOf(wideOutput);

            wchar_t temporaryName[MAX_PATH + 1];
            temporaryName[0] = L'\0';

            if (GetTempFileNameW(
                    directory.c_str(),
                    L"bfa",
                    0,
                    temporaryName) == 0)
            {
                error = FilesystemError::TemporaryFileCreationFailed;
                reportWin32Error(error, systemError);
                return false;
            }

            const std::wstring temporaryPath(temporaryName);
            bool success = false;

            const HANDLE handle = CreateFileW(
                temporaryPath.c_str(),
                GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);

            if (handle == INVALID_HANDLE_VALUE)
            {
                error = FilesystemError::TemporaryFileCreationFailed;
                reportWin32Error(error, systemError);
                DeleteFileW(temporaryPath.c_str());
                return false;
            }

            size_t written = 0;

            while (written < data.size())
            {
                DWORD chunk = static_cast<DWORD>(data.size() - written);
                const DWORD maximumChunk = 0x40000000UL;

                if (chunk > maximumChunk)
                    chunk = maximumChunk;

                DWORD chunkWritten = 0;

                if (!WriteFile(
                        handle,
                        data.data() + written,
                        chunk,
                        &chunkWritten,
                        nullptr))
                {
                    error = FilesystemError::WriteFailed;
                    reportWin32Error(error, systemError);
                    break;
                }

                if (chunkWritten == 0)
                {
                    error = FilesystemError::WriteFailed;
                    systemError = ERROR_WRITE_FAULT;
                    break;
                }

                written += chunkWritten;
            }

            if (error == FilesystemError::None)
            {
                if (!FlushFileBuffers(handle))
                {
                    error = FilesystemError::SyncFailed;
                    reportWin32Error(error, systemError);
                }
            }

            if (!CloseHandle(handle))
            {
                if (error == FilesystemError::None)
                {
                    error = FilesystemError::CloseFailed;
                    reportWin32Error(error, systemError);
                }
            }

            if (error == FilesystemError::None)
            {
                // Atomic no-replace publication: see the file header for
                // the MoveFileExW guarantee discussion.
                if (!MoveFileExW(
                        temporaryPath.c_str(),
                        wideOutput.c_str(),
                        MOVEFILE_WRITE_THROUGH))
                {
                    const DWORD lastError = GetLastError();
                    systemError = static_cast<int>(lastError);

                    if (lastError == ERROR_ALREADY_EXISTS ||
                        lastError == ERROR_FILE_EXISTS)
                        error = FilesystemError::DestinationExists;
                    else
                        error = FilesystemError::PublishFailed;
                }
                else
                {
                    success = true;
                }
            }

            // On success the temporary name no longer exists (it was
            // renamed); DeleteFileW is then a harmless no-op failure.
            // On every failure path this removes the temporary file.
            if (!success)
                DeleteFileW(temporaryPath.c_str());

            return success;
        }
    }
}

#endif // _WIN32
