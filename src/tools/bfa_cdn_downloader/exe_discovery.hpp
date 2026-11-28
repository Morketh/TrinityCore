#pragma once

#include "cdn_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    // Scans raw executable bytes for embedded NGDP endpoint URLs of
    // the form <root>/versions/<build> and <root>/cdns/<build>.
    //
    // This is pure static analysis: the executable is never mapped,
    // parsed as PE, or executed. Any file bytes may be scanned.
    //
    // Returns true when a matching versions+cdns endpoint pair with
    // the same root and build number was found. The first match wins;
    // file offsets are recorded as discovery evidence.
    bool discoverCdnEndpoints(
        const std::vector<uint8_t>& exeBytes,
        DiscoveredEndpoints& endpoints);

    // Streaming variant for large executables: reads the file in
    // chunks with an overlap window so URLs spanning chunk borders
    // are still found.
    bool discoverCdnEndpointsFromFile(
        const std::string& exePath,
        DiscoveredEndpoints& endpoints,
        std::string& errorOut);
}
