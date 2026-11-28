#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    // Portable filesystem helpers for the downloader. Unlike the
    // patch builder, the downloader owns its output tree and MAY
    // replace files it previously created (temporary files, stale or
    // corrupted downloads). It still never publishes partial content:
    // downloads go to a temporary name and are renamed into place
    // only after verification.

    bool pathExists(const std::string& path);

    // Returns -1 when the path does not exist or is not a file.
    long long fileSize(const std::string& path);

    bool makeDirectoriesRecursive(
        const std::string& path,
        std::string& errorOut);

    bool readFileWhole(
        const std::string& path,
        std::vector<uint8_t>& dataOut,
        std::string& errorOut);

    bool writeFileWhole(
        const std::string& path,
        const std::vector<uint8_t>& data,
        std::string& errorOut);

    bool removeFileIfExists(
        const std::string& path,
        std::string& errorOut);

    // Atomically moves `from` onto `to`, replacing any previous
    // content at `to` (POSIX rename / MoveFileExW with
    // MOVEFILE_REPLACE_EXISTING).
    bool renameReplace(
        const std::string& from,
        const std::string& to,
        std::string& errorOut);

    // Deterministic temporary name for a target path.
    std::string temporaryPathFor(const std::string& path);

    // Creates the parent directories of a file path.
    bool makeParentDirectories(
        const std::string& filePath,
        std::string& errorOut);

    // Joins with the platform-appropriate separator ('/' works on
    // both platforms for our purposes; Windows APIs accept it).
    std::string joinPath(
        const std::string& base,
        const std::string& leaf);
}
