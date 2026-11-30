#include "completeness.hpp"

#include <cstdio>

namespace cdn_downloader
{
    CompletenessReport evaluateCompleteness(
        const std::vector<RequiredObject>& required,
        size_t archivesExpected,
        size_t archivesAvailable)
    {
        CompletenessReport report;

        for (size_t i = 0; i < required.size(); ++i)
        {
            const RequiredObject& object = required[i];

            if (object.present && !object.validated)
            {
                std::string entry = object.name;

                if (!object.location.empty())
                    entry += " (" + object.location + ")";

                if (!object.detail.empty())
                    entry += ": " + object.detail;

                report.invalid.push_back(entry);
                continue;
            }

            if (!object.present)
            {
                std::string entry = object.name;

                if (!object.location.empty())
                    entry += " (" + object.location + ")";

                if (!object.detail.empty())
                    entry += ": " + object.detail;

                report.missing.push_back(entry);
            }
        }

        if (!report.invalid.empty())
        {
            report.state = SourceCompleteness::Invalid;
            report.summary =
                "source or object validation failed; refusing to report an "
                "installation";
            return report;
        }

        if (!report.missing.empty())
        {
            report.state = SourceCompleteness::Partial;
            report.summary =
                "source is incomplete; required objects are unavailable";
            return report;
        }

        if (archivesExpected > 0 && archivesAvailable == 0)
        {
            report.state = SourceCompleteness::Partial;
            report.summary =
                "no archive payload data is available even though the "
                "configuration lists archives";
            return report;
        }

        if (archivesExpected > 0 && archivesAvailable < archivesExpected)
        {
            char detail[220];
            std::snprintf(
                detail, sizeof(detail),
                "only %zu of %zu archives are available; acquisition is "
                "partial",
                archivesAvailable, archivesExpected);
            report.missing.push_back(detail);
            report.state = SourceCompleteness::Partial;
            report.summary = detail;
            return report;
        }

        report.state = SourceCompleteness::Complete;
        report.summary = "all required objects were acquired and validated";
        return report;
    }
}
