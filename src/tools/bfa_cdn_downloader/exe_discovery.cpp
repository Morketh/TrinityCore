#include "exe_discovery.hpp"

#include <cstdio>
#include <fstream>
#include <vector>

namespace bfa_cdn_downloader
{
    namespace
    {
        const size_t ScanChunkSize = 8u * 1024u * 1024u;
        const size_t ScanOverlap = 4096u;

        bool isUrlCharacter(char character)
        {
            if (character >= 'a' && character <= 'z')
                return true;
            if (character >= 'A' && character <= 'Z')
                return true;
            if (character >= '0' && character <= '9')
                return true;

            switch (character)
            {
                case '.':
                case '-':
                case '_':
                case '/':
                case ':':
                    return true;
                default:
                    break;
            }

            return false;
        }

        bool isDigitCharacter(char character)
        {
            return character >= '0' && character <= '9';
        }

        // Matches "<url>" ending with "/versions/<digits>" or
        // "/cdns/<digits>" starting at `position` (which points at
        // 'h' of http). Returns the end offset (exclusive) or 0.
        size_t matchEndpointUrl(
            const std::vector<uint8_t>& data,
            size_t baseOffset,
            size_t position,
            const char* suffix,
            std::string& urlOut,
            std::string& buildOut,
            size_t& absoluteOffsetOut)
        {
            // Scan the URL characters forward.
            size_t cursor = position;

            while (cursor < data.size() &&
                isUrlCharacter(static_cast<char>(data[cursor])))
                ++cursor;

            const std::string candidate(
                reinterpret_cast<const char*>(data.data()) + position,
                cursor - position);

            const std::string needle(suffix);
            const size_t needlePos = candidate.rfind(needle);

            if (needlePos == std::string::npos)
                return 0;

            const size_t digitsStart = needlePos + needle.size();

            if (digitsStart >= candidate.size())
                return 0;

            std::string build;

            for (size_t i = digitsStart; i < candidate.size(); ++i)
            {
                if (!isDigitCharacter(candidate[i]))
                    return 0;

                build.push_back(candidate[i]);
            }

            if (build.empty() || build.size() > 10)
                return 0;

            urlOut = candidate;
            buildOut = build;
            absoluteOffsetOut = baseOffset + position;
            return cursor;
        }

        bool scanBuffer(
            const std::vector<uint8_t>& data,
            size_t baseOffset,
            DiscoveredEndpoints& endpoints)
        {
            for (size_t i = 0; i + 8 < data.size(); ++i)
            {
                const bool httpHere =
                    data[i] == 'h' && data[i + 1] == 't' &&
                    data[i + 2] == 't' && data[i + 3] == 'p';

                if (!httpHere)
                    continue;

                // Only accept URL starts (preceded by a non-URL byte).
                if (i > 0 &&
                    isUrlCharacter(static_cast<char>(data[i - 1])))
                    continue;

                std::string url;
                std::string build;
                size_t absoluteOffset = 0;

                if (endpoints.versionsUrl.empty() &&
                    matchEndpointUrl(
                        data, baseOffset, i, "/versions/",
                        url, build, absoluteOffset) != 0)
                {
                    endpoints.versionsUrl = url;
                    endpoints.buildId = build;
                    endpoints.versionsUrlFileOffset = absoluteOffset;
                    endpoints.cdnRoot = url.substr(
                        0, url.size() -
                            (std::string("/versions/").size() +
                             build.size()));
                    continue;
                }

                if (endpoints.cdnsUrl.empty() &&
                    matchEndpointUrl(
                        data, baseOffset, i, "/cdns/",
                        url, build, absoluteOffset) != 0)
                {
                    endpoints.cdnsUrl = url;
                    endpoints.cdnsUrlFileOffset = absoluteOffset;

                    if (endpoints.buildId.empty())
                        endpoints.buildId = build;

                    if (endpoints.cdnRoot.empty())
                    {
                        endpoints.cdnRoot = url.substr(
                            0, url.size() -
                                (std::string("/cdns/").size() +
                                 build.size()));
                    }

                    continue;
                }
            }

            // The legacy Blizzard depot template is recorded as
            // context but is not treated as an active endpoint.
            const std::string depotNeedle =
                "${region}.depot.battle.net";
            std::string haystack(
                reinterpret_cast<const char*>(data.data()),
                data.size());

            if (haystack.find(depotNeedle) != std::string::npos)
                endpoints.legacyDepotTemplateFound = true;

            if (!endpoints.versionsUrl.empty() &&
                !endpoints.cdnsUrl.empty())
                return true;

            return false;
        }
    }

    bool discoverCdnEndpoints(
        const std::vector<uint8_t>& exeBytes,
        DiscoveredEndpoints& endpoints)
    {
        endpoints = DiscoveredEndpoints();
        scanBuffer(exeBytes, 0, endpoints);

        endpoints.found =
            !endpoints.versionsUrl.empty() &&
            !endpoints.cdnsUrl.empty() &&
            !endpoints.cdnRoot.empty() &&
            !endpoints.buildId.empty();

        // The versions and cdns endpoints must share one root.
        if (endpoints.found)
        {
            const std::string expectedVersions =
                endpoints.cdnRoot + "/versions/" + endpoints.buildId;
            const std::string expectedCdns =
                endpoints.cdnRoot + "/cdns/" + endpoints.buildId;

            if (endpoints.versionsUrl != expectedVersions ||
                endpoints.cdnsUrl != expectedCdns)
                endpoints.found = false;
        }

        return endpoints.found;
    }

    bool discoverCdnEndpointsFromFile(
        const std::string& exePath,
        DiscoveredEndpoints& endpoints,
        std::string& errorOut)
    {
        endpoints = DiscoveredEndpoints();

        std::ifstream input(exePath.c_str(), std::ios::binary);

        if (!input)
        {
            errorOut = "could not open executable: " + exePath;
            return false;
        }

        // Sliding window: `window` holds bytes starting at file
        // offset `windowStart`. After each scan, only the trailing
        // ScanOverlap bytes are kept so URLs spanning chunk borders
        // are still matched. Already-found endpoints are not
        // overwritten, so rescanning the overlap is harmless.
        std::vector<uint8_t> window;
        std::vector<uint8_t> chunk(ScanChunkSize);
        size_t windowStart = 0;
        bool complete = false;
        bool endOfFile = false;

        while (!complete && !endOfFile)
        {
            input.read(
                reinterpret_cast<char*>(chunk.data()),
                static_cast<std::streamsize>(chunk.size()));

            const size_t readBytes =
                static_cast<size_t>(input.gcount());

            if (readBytes < chunk.size())
                endOfFile = true;

            if (readBytes > 0)
                window.insert(
                    window.end(),
                    chunk.begin(),
                    chunk.begin() + readBytes);

            if (window.empty())
                break;

            if (scanBuffer(window, windowStart, endpoints))
                complete = true;

            if (window.size() > ScanOverlap)
            {
                const size_t keepFrom =
                    window.size() - ScanOverlap;
                windowStart += keepFrom;
                window.erase(
                    window.begin(),
                    window.begin() +
                        static_cast<std::ptrdiff_t>(keepFrom));
            }
        }

        if (input.bad())
        {
            errorOut = "read error while scanning: " + exePath;
            return false;
        }

        endpoints.found =
            !endpoints.versionsUrl.empty() &&
            !endpoints.cdnsUrl.empty() &&
            !endpoints.cdnRoot.empty() &&
            !endpoints.buildId.empty();

        if (endpoints.found)
        {
            const std::string expectedVersions =
                endpoints.cdnRoot + "/versions/" + endpoints.buildId;
            const std::string expectedCdns =
                endpoints.cdnRoot + "/cdns/" + endpoints.buildId;

            if (endpoints.versionsUrl != expectedVersions ||
                endpoints.cdnsUrl != expectedCdns)
                endpoints.found = false;
        }

        if (!endpoints.found)
        {
            errorOut =
                "no /versions/<build> + /cdns/<build> endpoint pair "
                "found in executable";
            return false;
        }

        return true;
    }
}
