#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cdn_downloader
{
    struct ParsedUrl
    {
        bool secure;
        std::string host;
        int port;
        std::string path;

        ParsedUrl()
            : secure(false),
              port(80)
        {
        }
    };

    bool parseUrl(
        const std::string& url,
        ParsedUrl& parsedOut,
        std::string& errorOut);

    struct HttpRequestOptions
    {
        int timeoutSeconds;
        bool hasRange;
        uint64_t rangeStart;
        uint64_t rangeEnd;
        bool allowInsecureTls;

        HttpRequestOptions()
            : timeoutSeconds(30),
              hasRange(false),
              rangeStart(0),
              rangeEnd(0),
              allowInsecureTls(false)
        {
        }
    };

    struct HttpResult
    {
        long status;
        uint64_t bodyBytes;
        std::string contentType;
        bool tlsCertificateVerified;
        std::string contentRange;
        // URL that finally produced the response, after any redirects.
        std::string finalUrl;

        HttpResult()
            : status(0),
              bodyBytes(0),
              tlsCertificateVerified(false)
        {
        }
    };

    // Body sink: receives decoded body bytes; return false to abort
    // the transfer (reported as an aborted error, not a protocol
    // failure).
    typedef bool (*HttpBodySink)(
        const uint8_t* data,
        size_t length,
        void* context);

    // Performs an HTTP/1.1 GET with:
    //   - connect/send/receive timeouts (timeoutSeconds);
    //   - transparent redirect following (max 5, http/https only);
    //   - chunked transfer decoding and Content-Length handling;
    //   - TLS via OpenSSL with certificate verification unless
    //     allowInsecureTls is set (result records what happened);
    //   - optional single byte range.
    // Returns true only when a final 2xx response body was fully
    // transferred to the sink. HTTP >= 400 is reported via
    // result.status with a false return and an explanatory error.
    bool httpGet(
        const std::string& url,
        const HttpRequestOptions& options,
        HttpResult& result,
        HttpBodySink sink,
        void* sinkContext,
        std::string& errorOut);

    // Convenience: GET into a byte vector (with an optional size cap
    // to bound memory; cap == 0 means unbounded).
    bool httpGetToBuffer(
        const std::string& url,
        const HttpRequestOptions& options,
        HttpResult& result,
        std::vector<uint8_t>& bodyOut,
        uint64_t maxBytes,
        std::string& errorOut);

    // Convenience: GET into a string.
    bool httpGetToString(
        const std::string& url,
        const HttpRequestOptions& options,
        HttpResult& result,
        std::string& bodyOut,
        uint64_t maxBytes,
        std::string& errorOut);
}
