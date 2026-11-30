#pragma once

#include "http_client.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace cdn_downloader
{
    // Outcome of one acquisition attempt. The distinctions matter: an object
    // that is absent, an object the endpoint refuses to serve, a transport
    // failure and corrupt bytes are four different operational problems.
    enum class AcquireStatus
    {
        Acquired,          // bytes retrieved and validated
        ExistingValid,     // destination already held a valid copy
        ExistingInvalid,   // destination existed but failed validation
        NotFound,          // 404/410: not on this endpoint
        Unavailable,       // 403/401: present but refused
        TransportFailure,  // connect/read error, timeout, truncated stream
        InvalidResponse,   // wrong status or wrong number of bytes
        IntegrityFailure   // BLTE structure or frame hash did not verify
    };

    const char* acquireStatusName(AcquireStatus status);

    // What can be validated about the retrieved bytes. Archive indexes are raw
    // binary objects (verified structurally by the index parser); payloads are
    // BLTE and are verified frame by frame.
    enum class AcquireValidation
    {
        Blte,
        Raw
    };

    struct AcquireRequest
    {
        std::string url;
        std::string ekeyHex;      // recorded for reporting, not usable as a check
        uint64_t offset;          // source offset inside the object
        uint64_t length;          // bytes to fetch; 0 means "whole object"
        bool useRange;
        int maxAttempts;          // bounded; 1 means no retry
        AcquireValidation validation;

        AcquireRequest()
            : offset(0),
              length(0),
              useRange(false),
              maxAttempts(3),
              validation(AcquireValidation::Blte)
        {
        }
    };

    struct AcquireResult
    {
        AcquireStatus status;
        std::string detail;
        std::string finalUrl;
        long httpStatus;
        uint64_t bytes;
        int attempts;
        bool rangeHonoured;
        bool blteVerified;

        AcquireResult()
            : status(AcquireStatus::TransportFailure),
              httpStatus(0),
              bytes(0),
              attempts(0),
              rangeHonoured(false),
              blteVerified(false)
        {
        }
    };

    // Retrieves an object (or a byte range of it) and validates what came back.
    //
    // Validation performed, and deliberately limited to what is verifiable
    // without the encoding table:
    //   - the response is 2xx, and a ranged request is answered with 206 and a
    //     Content-Range that starts at the requested offset;
    //   - the byte count equals the requested length (or the full object when
    //     no length was given);
    //   - the bytes are BLTE and every frame hash verifies;
    //   - the decoded length matches the sum of the frame logical sizes.
    //
    // The encoding key cannot be checked here: on real 11.2.5 data it equals
    // neither MD5(encoded bytes) nor MD5(decoded bytes) - both were measured -
    // and resolving it needs the encoding table. It is recorded, not trusted.
    bool acquireObject(
        const AcquireRequest& request,
        const HttpRequestOptions& options,
        std::vector<uint8_t>& bytesOut,
        AcquireResult& resultOut);

    // Same, written through a temporary file and renamed only after validation,
    // so an interrupted run cannot leave a file that looks complete.
    bool acquireObjectToFile(
        const AcquireRequest& request,
        const HttpRequestOptions& options,
        const std::string& destinationPath,
        AcquireResult& resultOut);

    // True when the bytes are BLTE with valid frames. `decodedSizeOut` is set
    // to the sum of the frame logical sizes.
    bool validateBlteBytes(
        const std::vector<uint8_t>& bytes,
        uint64_t& decodedSizeOut,
        std::string& errorOut);

    std::string acquireDefaultDetail(AcquireStatus status);
}
