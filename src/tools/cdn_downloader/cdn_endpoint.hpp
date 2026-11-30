#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cdn_downloader
{
    // What an executable tells us about where its CDN lives. 11.x clients
    // carry URL templates rather than discovery URLs; 8.x clients carried the
    // discovery URLs themselves. Both shapes are represented so the same
    // scanner serves either build family without vendor strings.
    struct CdnEndpointProfile
    {
        // e.g. "http://host/63704/%s/%s/%s" (three conversions: path, xx/yy,
        // hash) or, for a trailing-index form, "http://host/%s/%s/%s.index".
        std::string objectBaseTemplate;

        // e.g. "http://%s/%s/config/%c%c/%c%c/%s"
        std::string configBaseTemplate;

        // Build number baked into the object template, empty when absent.
        std::string buildId;

        // Content path from the cdns table ("tpr/wow"); never derived from
        // the executable.
        std::string pathName;

        // Legacy discovery: 8.x clients embed "/versions/<digits>" and
        // "/cdns/<digits>".
        bool hasLegacyDiscovery;
        std::string versionsUrl;
        std::string cdnsUrl;

        CdnEndpointProfile()
            : hasLegacyDiscovery(false)
        {
        }
    };

    enum class EndpointScanStatus
    {
        Found,      // at least one usable template was located
        Missing,    // nothing template-like in the image
        Malformed   // template-like strings exist but none is usable
    };

    // Scans a binary image (the executable is only read, never executed or
    // modified) for endpoint templates. `detail` explains a Missing or
    // Malformed result and names the offending string when there is one.
    EndpointScanStatus scanCdnEndpoints(
        const std::vector<uint8_t>& image,
        CdnEndpointProfile& profileOut,
        std::string& detailOut);

    // True when the template expands to three conversions, which is what the
    // object route requires.
    bool validateObjectTemplate(
        const std::string& text,
        std::string& errorOut);

    // True when the template expands to the five conversions of the config
    // route (%s/%s/config/%c%c/%c%c/%s). Any host form is accepted; the
    // caller supplies the host when expanding it.
    bool validateConfigTemplate(
        const std::string& text,
        std::string& errorOut);

    // Expands the config template for a concrete host, content path and hash.
    // Returns false when the template or inputs are unusable.
    bool expandConfigUrl(
        const std::string& configTemplate,
        const std::string& hostOrBase,
        const std::string& pathName,
        const std::string& hashHex,
        std::string& urlOut,
        std::string& errorOut);

    // Expands an object template. `pathName` may be empty when the template
    // already contains the path.
    bool expandObjectUrl(
        const std::string& objectTemplate,
        const std::string& pathName,
        const std::string& hashHex,
        std::string& urlOut,
        std::string& errorOut);
}
