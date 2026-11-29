#pragma once

#include "casc_index.hpp"
#include "cdn_types.hpp"
#include "http_client.hpp"
#include "progress.hpp"

#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    // One independently fetchable archive fragment from a validated
    // CDN archive index. The index offset/size pair is the byte range
    // inside the archive payload object.
    struct ArchiveFragmentPlan
    {
        std::string archiveClass;   // "data" or "patch"
        std::string archiveHash;    // archive/index identity (EKey)
        std::string fragmentKey;    // fragment EKey from the index
        uint64_t offset;
        uint64_t size;
        std::string requiredRange;  // "bytes <start>-<end>"
        std::string destinationPath;
        std::string sourceIndex;

        ArchiveFragmentPlan()
            : offset(0),
              size(0)
        {
        }
    };

    // Builds a deterministic, deduplicated plan from a verified index.
    // Exact duplicate (key, offset, size) references are collapsed;
    // overlapping distinct fragments are retained because the index
    // does not establish that either is redundant.
    bool buildArchiveFragmentPlan(
        const ArchiveIndexInfo& index,
        const std::string& archiveHash,
        const std::string& archiveClass,
        const std::string& destinationPath,
        std::vector<ArchiveFragmentPlan>& planOut,
        std::string& errorOut);

    bool parseContentRange(
        const std::string& value,
        uint64_t& startOut,
        uint64_t& endOut,
        uint64_t& totalOut);

    // Acquires archive fragments into a sparse .part file and publishes
    // the archive only after every planned fragment has been verified.
    // Existing complete fragments are revalidated by MD5 before being
    // skipped. `maxFragments` > 0 intentionally acquires only the first
    // deterministic fragments and leaves the archive partial.
    // `jobs` bounds concurrent fragment transfers (1 = serial).
    bool acquireArchivePayload(
        const std::vector<ArchiveFragmentPlan>& plan,
        const std::vector<std::string>& archiveUrls,
        const std::string& archivePath,
        const std::string& relativePath,
        size_t maxFragments,
        size_t jobs,
        const HttpRequestOptions& httpOptions,
        bool verbose,
        ProgressReporter* progress,
        std::ostream& log,
        std::vector<ManifestAttempt>& attemptsOut,
        bool& completeOut,
        bool& skippedExistingOut,
        std::string& errorOut);
}
