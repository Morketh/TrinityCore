// POSIX filesystem backend for the BFA client builder.
//
// Guarantees (unchanged from the original POSIX-only implementation):
//   - the temporary file is created with mkstemp() in the destination
//     directory, so publication is a same-directory link();
//   - complete writes with EINTR retry;
//   - fchmod() applies the requested permission bits;
//   - fsync() before close, so published contents reach stable storage;
//   - link() publishes atomically and fails with EEXIST when the
//     destination exists — a kernel-level no-replace guarantee with no
//     check-then-rename race;
//   - the temporary file is unlinked on every exit path.

#include "filesystem.hpp"

#ifndef _WIN32

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <limits>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

namespace bfa_client_builder
{
    namespace platform
    {
        bool writeFileAtomicallyNoReplace(
            const std::string& outputPath,
            const std::vector<uint8_t>& data,
            uint32_t modeBits,
            FilesystemError& error,
            int& systemError)
        {
            error = FilesystemError::None;
            systemError = 0;

            if (outputPath.empty())
            {
                error = FilesystemError::EmptyPath;
                return false;
            }

            std::string temporaryPath = outputPath + ".tmp.XXXXXX";
            std::vector<char> temporaryName(
                temporaryPath.begin(), temporaryPath.end());
            temporaryName.push_back('\0');

            const int descriptor = mkstemp(temporaryName.data());

            if (descriptor < 0)
            {
                error = FilesystemError::TemporaryFileCreationFailed;
                systemError = errno;
                return false;
            }

            temporaryPath.assign(temporaryName.data());

            bool success = false;

            if (fchmod(descriptor, static_cast<mode_t>(modeBits)) != 0)
            {
                error = FilesystemError::PermissionChangeFailed;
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

                        error = FilesystemError::WriteFailed;
                        systemError = errno;
                        break;
                    }

                    if (result == 0)
                    {
                        error = FilesystemError::WriteFailed;
                        systemError = EIO;
                        break;
                    }

                    written += static_cast<size_t>(result);
                }

                if (error == FilesystemError::None)
                {
                    if (fsync(descriptor) != 0)
                    {
                        error = FilesystemError::SyncFailed;
                        systemError = errno;
                    }
                }
            }

            if (close(descriptor) != 0)
            {
                if (error == FilesystemError::None)
                {
                    error = FilesystemError::CloseFailed;
                    systemError = errno;
                }
            }

            if (error == FilesystemError::None)
            {
                if (link(temporaryPath.c_str(), outputPath.c_str()) != 0)
                {
                    if (errno == EEXIST)
                        error = FilesystemError::DestinationExists;
                    else
                        error = FilesystemError::PublishFailed;

                    systemError = errno;
                }
                else
                {
                    success = true;
                }
            }

            // The temporary inode is always removed; after a successful
            // link() this only drops the temporary name.
            unlink(temporaryPath.c_str());

            return success;
        }
    }
}

#endif // !_WIN32
