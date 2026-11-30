#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace cdn_downloader
{
    // Three-state outcome of an acquisition attempt. A partial source must
    // never be reported as a complete installation: the distinction is the
    // whole point of this type.
    enum class SourceCompleteness
    {
        Complete,  // every required object was acquired and validated
        Partial,   // something required is missing from the source
        Invalid    // the source or the data it served failed validation
    };

    inline const char* sourceCompletenessName(SourceCompleteness state)
    {
        switch (state)
        {
            case SourceCompleteness::Complete:
                return "COMPLETE";
            case SourceCompleteness::Partial:
                return "PARTIAL";
            case SourceCompleteness::Invalid:
                return "INVALID";
        }

        return "UNKNOWN";
    }

    // One object the operation depends on. `present` means the source served
    // it; `validated` means the bytes were parsed and checked. A present but
    // unvalidated object is an INVALID source, not a missing one.
    struct RequiredObject
    {
        std::string name;
        std::string location;
        bool present;
        bool validated;
        std::string detail;

        RequiredObject()
            : present(false),
              validated(false)
        {
        }
    };

    struct CompletenessReport
    {
        SourceCompleteness state;
        std::vector<std::string> missing;
        std::vector<std::string> invalid;
        std::string summary;

        CompletenessReport()
            : state(SourceCompleteness::Invalid)
        {
        }
    };

    // Evaluates the state from required objects plus optional coverage
    // figures. Rules, in order:
    //   1. any required object present but not validated -> Invalid;
    //   2. any required object absent                      -> Partial;
    //   3. archives expected but none available            -> Partial;
    //   4. otherwise                                       -> Complete.
    CompletenessReport evaluateCompleteness(
        const std::vector<RequiredObject>& required,
        size_t archivesExpected,
        size_t archivesAvailable);
}
