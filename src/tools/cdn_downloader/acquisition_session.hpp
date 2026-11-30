#pragma once

#include "acquisition.hpp"
#include "completeness.hpp"

#include <string>
#include <vector>

namespace cdn_downloader
{
    // One object the session has to obtain. `relativePath` is the install-tree
    // path the object belongs at; when it is empty the session has no verified
    // mapping for the object and reports it as unresolved instead of guessing.
    struct SessionObject
    {
        std::string name;
        std::string url;
        std::string relativePath;
        uint64_t offset;
        uint64_t length;
        bool useRange;
        bool required;

        SessionObject()
            : offset(0),
              length(0),
              useRange(false),
              required(true)
        {
        }
    };

    struct SessionEntryResult
    {
        std::string name;
        std::string relativePath;
        AcquireStatus status;
        std::string detail;
        uint64_t bytes;

        SessionEntryResult()
            : status(AcquireStatus::TransportFailure),
              bytes(0)
        {
        }
    };

    struct SessionReport
    {
        SourceCompleteness state;
        std::string summary;
        size_t acquired;
        size_t skipped;
        size_t failed;
        size_t unresolved;
        std::vector<SessionEntryResult> entries;

        SessionReport()
            : state(SourceCompleteness::Invalid),
              acquired(0),
              skipped(0),
              failed(0),
              unresolved(0)
        {
        }
    };

    // Coordinates acquisition of a set of objects into an output tree.
    //
    // The session owns no transport and no parsing: it takes an already built
    // object list and an HTTP option set, asks acquisition to fetch each object
    // into its destination, and folds the per-object outcomes into the same
    // three-state model the probe uses.
    //
    // State rules:
    //   - any integrity or response failure            -> INVALID
    //   - any unresolved, missing or unavailable object -> PARTIAL
    //   - everything acquired or already valid          -> COMPLETE
    class AcquisitionSession
    {
    public:
        AcquisitionSession(
            std::string outputDirectory,
            HttpRequestOptions options);

        void setMaxAttempts(int attempts);
        void addObject(const SessionObject& object);
        size_t objectCount() const;

        // Runs every object in order and returns true when the resulting state
        // is COMPLETE. The report is available either way.
        bool run();

        const SessionReport& report() const;

        // Destination path for an object, or empty when it has no mapping.
        std::string destinationFor(const SessionObject& object) const;

    private:
        void classify(SessionReport& report) const;

        std::string outputDirectory_;
        HttpRequestOptions options_;
        int maxAttempts_;
        std::vector<SessionObject> objects_;
        SessionReport report_;
        bool ran_;
    };
}
