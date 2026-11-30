#include "acquisition_session.hpp"

#include <cstdio>

namespace cdn_downloader
{
    namespace
    {
        std::string joinOutput(
            const std::string& directory,
            const std::string& relative)
        {
            if (directory.empty())
                return relative;

            const char last = directory[directory.size() - 1];

            if (last == '/' || last == '\\')
                return directory + relative;

            return directory + "/" + relative;
        }
    }

    AcquisitionSession::AcquisitionSession(
        std::string outputDirectory,
        HttpRequestOptions options)
        : outputDirectory_(outputDirectory),
          options_(options),
          maxAttempts_(3),
          ran_(false)
    {
    }

    void AcquisitionSession::setMaxAttempts(int attempts)
    {
        if (attempts < 1)
            maxAttempts_ = 1;
        else
            maxAttempts_ = attempts;
    }

    void AcquisitionSession::addObject(const SessionObject& object)
    {
        objects_.push_back(object);
    }

    size_t AcquisitionSession::objectCount() const
    {
        return objects_.size();
    }

    std::string AcquisitionSession::destinationFor(
        const SessionObject& object) const
    {
        if (object.relativePath.empty())
            return std::string();

        return joinOutput(outputDirectory_, object.relativePath);
    }

    void AcquisitionSession::classify(SessionReport& report) const
    {
        if (report.failed > 0)
        {
            report.state = SourceCompleteness::Invalid;
            report.summary =
                "one or more objects failed validation; the session result "
                "is not trustworthy";
            return;
        }

        if (report.unresolved > 0)
        {
            report.state = SourceCompleteness::Partial;
            report.summary =
                "some objects have no verified destination mapping";
            return;
        }

        if (report.skipped > 0 && report.acquired == 0)
        {
            report.state = SourceCompleteness::Complete;
            report.summary =
                "every object was already present and validated";
            return;
        }

        if (report.acquired + report.skipped == objects_.size())
        {
            report.state = SourceCompleteness::Complete;
            report.summary = "every object was acquired and validated";
            return;
        }

        report.state = SourceCompleteness::Partial;
        report.summary = "some objects were not acquired";
    }

    bool AcquisitionSession::run()
    {
        report_ = SessionReport();
        ran_ = true;

        for (size_t i = 0; i < objects_.size(); ++i)
        {
            const SessionObject& object = objects_[i];

            SessionEntryResult entry;
            entry.name = object.name;
            entry.relativePath = object.relativePath;

            const std::string destination = destinationFor(object);

            if (destination.empty())
            {
                entry.status = AcquireStatus::NotFound;
                entry.detail =
                    "no verified mapping for this object; refusing to "
                    "invent a destination";
                ++report_.unresolved;
                report_.entries.push_back(entry);
                continue;
            }

            AcquireRequest request;
            request.url = object.url;
            request.offset = object.offset;
            request.length = object.length;
            request.useRange = object.useRange;
            request.maxAttempts = maxAttempts_;

            // The ".index" route serves raw index objects; every other object
            // on the data route is BLTE.
            const std::string suffix = ".index";
            const bool isIndex =
                object.url.size() >= suffix.size() &&
                object.url.compare(
                    object.url.size() - suffix.size(),
                    suffix.size(), suffix) == 0;
            if (isIndex)
                request.validation = AcquireValidation::Raw;
            else
                request.validation = AcquireValidation::Blte;

            AcquireResult result;

            acquireObjectToFile(request, options_, destination, result);

            entry.status = result.status;
            entry.detail = result.detail;
            entry.bytes = result.bytes;

            switch (result.status)
            {
                case AcquireStatus::Acquired:
                    ++report_.acquired;
                    break;
                case AcquireStatus::ExistingValid:
                    ++report_.skipped;
                    break;
                case AcquireStatus::NotFound:
                case AcquireStatus::Unavailable:
                case AcquireStatus::TransportFailure:
                    if (object.required)
                        ++report_.unresolved;
                    else
                        ++report_.skipped;
                    break;
                default:
                    ++report_.failed;
                    break;
            }

            report_.entries.push_back(entry);
        }

        classify(report_);
        return report_.state == SourceCompleteness::Complete;
    }

    const SessionReport& AcquisitionSession::report() const
    {
        return report_;
    }
}
