#pragma once

#include <cstdint>
#include <string>

namespace bfa_client_builder
{
    struct PreflightEndpoint
    {
        std::string host;
        uint16_t port;

        PreflightEndpoint()
            : port(0)
        {
        }
    };

    struct PreflightOptions
    {
        std::string cdnHost;
        uint16_t cdnPort;
        std::string authHost;
        uint16_t authPort;
        uint16_t restPort;
        bool requireRest;
        int timeoutSeconds;

        PreflightOptions()
            : cdnPort(80),
              authPort(1119),
              restPort(8081),
              requireRest(false),
              timeoutSeconds(5)
        {
        }
    };

    struct PreflightResult
    {
        bool passed;
        std::string failureStage;

        PreflightResult()
            : passed(false)
        {
        }
    };

    // Runs every mandatory check and prints the checklist as each check
    // completes. Nothing is written to disk here.
    bool runPreflight(
        const PreflightOptions& options,
        PreflightResult& result);

    // Parses "host", "host:port", "[v6]:port" into an endpoint. Returns
    // false for empty hosts or ports outside 1-65535.
    bool parseEndpoint(
        const std::string& text,
        uint16_t defaultPort,
        PreflightEndpoint& out);
}
