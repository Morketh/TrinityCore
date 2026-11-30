#include "acquisition.hpp"

#include "blte.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>

#ifdef _WIN32
#include <direct.h>
#define TWW_MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#define TWW_MKDIR(path) mkdir(path, 0755)
#endif

namespace cdn_downloader
{
    namespace
    {
        bool readWholeFile(
            const std::string& path,
            std::vector<uint8_t>& out)
        {
            std::ifstream stream(path.c_str(), std::ios::binary);

            if (!stream.is_open())
                return false;

            out.assign(
                (std::istreambuf_iterator<char>(stream)),
                std::istreambuf_iterator<char>());
            return true;
        }

        bool writeAtomically(
            const std::string& path,
            const std::vector<uint8_t>& bytes,
            std::string& errorOut)
        {
            const std::string temporary = path + ".part";

            {
                std::ofstream stream(
                    temporary.c_str(),
                    std::ios::binary | std::ios::trunc);

                if (!stream.is_open())
                {
                    errorOut = "cannot open temporary file: " + temporary;
                    return false;
                }

                stream.write(
                    reinterpret_cast<const char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));

                if (!stream.good())
                {
                    stream.close();
                    std::remove(temporary.c_str());
                    errorOut = "failed writing temporary file";
                    return false;
                }
            }

            if (std::rename(temporary.c_str(), path.c_str()) != 0)
            {
                std::remove(temporary.c_str());
                errorOut = "failed to rename into place: " + path;
                return false;
            }

            return true;
        }

        bool makeParents(const std::string& path)
        {
            const size_t slash = path.find_last_of("/\\");

            if (slash == std::string::npos)
                return true;

            std::string directory = path.substr(0, slash);

            for (size_t i = 1; i <= directory.size(); ++i)
            {
                if (i != directory.size() && directory[i] != '/')
                    continue;

                const std::string partial = directory.substr(0, i);

                if (partial.empty())
                    continue;

                // mkdir returns EEXIST for directories that are already there,
                // which is the normal case on resume.
                if (TWW_MKDIR(partial.c_str()) != 0)
                {
                    std::ifstream probe(partial.c_str());
                    if (!probe.is_open())
                        return false;
                }
            }

            return true;
        }

        AcquireStatus classifyStatus(long status)
        {
            if (status == 404 || status == 410)
                return AcquireStatus::NotFound;

            if (status == 401 || status == 403)
                return AcquireStatus::Unavailable;

            if (status >= 500)
                return AcquireStatus::TransportFailure;

            return AcquireStatus::InvalidResponse;
        }

        bool retryable(AcquireStatus status)
        {
            return status == AcquireStatus::TransportFailure;
        }
    }

    const char* acquireStatusName(AcquireStatus status)
    {
        switch (status)
        {
            case AcquireStatus::Acquired:
                return "acquired";
            case AcquireStatus::ExistingValid:
                return "existing-valid";
            case AcquireStatus::ExistingInvalid:
                return "existing-invalid";
            case AcquireStatus::NotFound:
                return "not-found";
            case AcquireStatus::Unavailable:
                return "unavailable";
            case AcquireStatus::TransportFailure:
                return "transport-failure";
            case AcquireStatus::InvalidResponse:
                return "invalid-response";
            case AcquireStatus::IntegrityFailure:
                return "integrity-failure";
        }

        return "unknown";
    }

    std::string acquireDefaultDetail(AcquireStatus status)
    {
        switch (status)
        {
            case AcquireStatus::Acquired:
                return "object acquired and validated";
            case AcquireStatus::ExistingValid:
                return "existing file already validates";
            case AcquireStatus::ExistingInvalid:
                return "existing file failed validation and was replaced";
            case AcquireStatus::NotFound:
                return "object is not present on this endpoint";
            case AcquireStatus::Unavailable:
                return "endpoint refused to serve the object";
            case AcquireStatus::TransportFailure:
                return "transport failure";
            case AcquireStatus::InvalidResponse:
                return "response did not match the request";
            case AcquireStatus::IntegrityFailure:
                return "object failed integrity validation";
        }

        return "unknown";
    }

    bool validateBlteBytes(
        const std::vector<uint8_t>& bytes,
        uint64_t& decodedSizeOut,
        std::string& errorOut)
    {
        decodedSizeOut = 0;
        errorOut.clear();

        BlteHeaderInfo header;

        if (!parseBlteHeader(bytes, header, errorOut))
            return false;

        if (!header.present)
        {
            errorOut = "object is not BLTE";
            return false;
        }

        uint64_t expected = 0;

        for (size_t i = 0; i < header.blocks.size(); ++i)
            expected += header.blocks[i].logicalSize;

        std::vector<uint8_t> decoded;

        if (!decodeBlteBuffer(
                bytes, static_cast<long long>(expected), decoded, errorOut))
        {
            return false;
        }

        if (decoded.size() != expected)
        {
            errorOut = "decoded size does not match the frame table";
            return false;
        }

        decodedSizeOut = expected;
        return true;
    }

    bool acquireObject(
        const AcquireRequest& request,
        const HttpRequestOptions& options,
        std::vector<uint8_t>& bytesOut,
        AcquireResult& resultOut)
    {
        bytesOut.clear();
        resultOut = AcquireResult();
        resultOut.status = AcquireStatus::TransportFailure;

        if (request.url.empty())
        {
            resultOut.detail = "no URL supplied";
            return false;
        }

        const int attempts = request.maxAttempts < 1 ? 1 : request.maxAttempts;

        for (int attempt = 1; attempt <= attempts; ++attempt)
        {
            resultOut.attempts = attempt;

            HttpRequestOptions rangeOptions = options;
            rangeOptions.hasRange = request.useRange;

            if (request.useRange)
            {
                rangeOptions.rangeStart = request.offset;

                if (request.length > 0)
                    rangeOptions.rangeEnd = request.offset + request.length - 1;
                else
                    rangeOptions.rangeEnd = request.offset;
            }

            HttpResult httpResult;
            std::vector<uint8_t> body;
            std::string error;

            const bool ok = httpGetToBuffer(
                request.url, rangeOptions, httpResult, body,
                request.length == 0 ? 0 : request.length + 1, error);

            resultOut.httpStatus = httpResult.status;
            resultOut.finalUrl = httpResult.finalUrl;

            if (!ok)
            {
                // httpGetToBuffer reports HTTP >= 400 through the status.
                if (httpResult.status >= 400)
                {
                    resultOut.status = classifyStatus(httpResult.status);
                    resultOut.detail = httpResult.status >= 500
                        ? "server error " + std::to_string(httpResult.status)
                        : acquireDefaultDetail(resultOut.status);
                }
                else
                {
                    resultOut.status = AcquireStatus::TransportFailure;
                    resultOut.detail = error;
                }

                if (retryable(resultOut.status) && attempt < attempts)
                    continue;

                return false;
            }

            if (request.useRange)
            {
                if (httpResult.status == 206)
                {
                    resultOut.rangeHonoured = true;
                }
                else if (httpResult.status == 200)
                {
                    // Server ignored the range. Accept only when the caller
                    // asked for the whole object from offset 0.
                    if (request.offset != 0)
                    {
                        resultOut.status = AcquireStatus::InvalidResponse;
                        resultOut.detail =
                            "server ignored the range request";
                        return false;
                    }

                    resultOut.rangeHonoured = false;
                }
                else
                {
                    resultOut.status = classifyStatus(httpResult.status);
                    resultOut.detail = acquireDefaultDetail(resultOut.status);
                    return false;
                }
            }

            if (request.length > 0 && body.size() != request.length)
            {
                char detail[160];
                std::snprintf(
                    detail, sizeof(detail),
                    "expected %llu bytes, received %zu",
                    static_cast<unsigned long long>(request.length),
                    body.size());
                resultOut.status = AcquireStatus::InvalidResponse;
                resultOut.detail = detail;
                return false;
            }

            if (body.empty())
            {
                resultOut.status = AcquireStatus::InvalidResponse;
                resultOut.detail = "empty response body";
                return false;
            }

            if (request.validation == AcquireValidation::Blte)
            {
                uint64_t decodedSize = 0;

                if (!validateBlteBytes(body, decodedSize, error))
                {
                    resultOut.status = AcquireStatus::IntegrityFailure;
                    resultOut.detail = error;
                    return false;
                }

                resultOut.blteVerified = true;
            }

            bytesOut.swap(body);
            resultOut.bytes = bytesOut.size();
            resultOut.status = AcquireStatus::Acquired;
            resultOut.detail = acquireDefaultDetail(resultOut.status);
            return true;
        }

        return false;
    }

    bool acquireObjectToFile(
        const AcquireRequest& request,
        const HttpRequestOptions& options,
        const std::string& destinationPath,
        AcquireResult& resultOut)
    {
        std::vector<uint8_t> existing;

        if (readWholeFile(destinationPath, existing))
        {
            uint64_t ignored = 0;
            std::string error;
            bool existingValid = false;

            if (request.validation == AcquireValidation::Blte)
            {
                existingValid = validateBlteBytes(existing, ignored, error);
            }
            else
            {
                existingValid = !existing.empty();
            }

            if (existingValid)
            {
                resultOut = AcquireResult();
                resultOut.status = AcquireStatus::ExistingValid;
                resultOut.detail = acquireDefaultDetail(resultOut.status);
                resultOut.bytes = existing.size();
                resultOut.blteVerified = true;
                return true;
            }

            // Existing bytes are unusable; fall through and replace them.
            existing.clear();
        }

        std::vector<uint8_t> bytes;
        AcquireResult collected;

        if (!acquireObject(request, options, bytes, collected))
        {
            resultOut = collected;
            return false;
        }

        if (!makeParents(destinationPath))
        {
            resultOut = collected;
            resultOut.status = AcquireStatus::TransportFailure;
            resultOut.detail = "cannot create destination directory";
            return false;
        }

        std::string error;

        if (!writeAtomically(destinationPath, bytes, error))
        {
            resultOut = collected;
            resultOut.status = AcquireStatus::TransportFailure;
            resultOut.detail = error;
            return false;
        }

        resultOut = collected;
        return true;
    }
}
