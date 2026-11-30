#pragma once

#include "completeness.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace cdn_downloader
{
    // One file to place into the output tree. `relativePath` must come from
    // verified metadata; an empty value means the mapping is unknown and the
    // item is reported unresolved rather than guessed.
    struct MaterializeItem
    {
        std::string logicalName;
        std::string sourcePath;
        std::string relativePath;
    };

    struct MaterializeEntry
    {
        std::string name;
        std::string relativePath;
        bool written;
        std::string detail;
        uint64_t bytes;

        MaterializeEntry()
            : written(false),
              bytes(0)
        {
        }
    };

    struct MaterializeReport
    {
        SourceCompleteness state;
        std::string summary;
        size_t written;
        size_t skipped;
        size_t unresolved;
        size_t failed;
        std::vector<MaterializeEntry> entries;

        MaterializeReport()
            : state(SourceCompleteness::Invalid),
              written(0),
              skipped(0),
              unresolved(0),
              failed(0)
        {
        }
    };

    // Rejects absolute paths, drive letters, backslashes, empty segments and
    // any ".." component. Only forward-slash relative paths are accepted.
    bool validateRelativePath(
        const std::string& relativePath,
        std::string& errorOut);

    // Install-tree paths supported by verified evidence from the 11.2.5 client:
    // archive indexes live at Data/indices/<hash>.index and configuration
    // bodies at Data/config/xx/yy/<hash>. Nothing else is mapped, because the
    // manifests that would justify other paths are not available.
    std::string indexInstallPath(const std::string& hashHex);
    std::string configInstallPath(const std::string& hashHex);

    // Places validated files into the output tree with atomic replacement.
    // Existing identical content is skipped; differing content is replaced only
    // for items the caller marked as materializable (a non-empty path).
    MaterializeReport materialize(
        const std::vector<MaterializeItem>& items,
        const std::string& outputDirectory,
        bool dryRun);
}
