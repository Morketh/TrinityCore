#include "cdn_route.hpp"

namespace cdn_downloader
{
    CdnRoute::CdnRoute()
        : indexSuffix(".index")
    {
    }

    CdnRoute CdnRoute::forPath(const std::string& path)
    {
        CdnRoute route;

        if (path.empty())
        {
            route.configPrefix = "config";
            route.objectPrefix = "data";
            route.patchPrefix = "data";
            return route;
        }

        route.configPrefix = path + "/config";
        route.objectPrefix = path + "/data";
        route.patchPrefix = path + "/data";
        return route;
    }

    CdnRoute CdnRoute::legacyBfa()
    {
        CdnRoute route;
        route.configPrefix = "cdn/config";
        route.objectPrefix = "cdn/data";
        route.patchPrefix = "cdn/patch";
        return route;
    }

    bool CdnRoute::validate(std::string& errorOut) const
    {
        errorOut.clear();

        const std::string* prefixes[3];
        prefixes[0] = &configPrefix;
        prefixes[1] = &objectPrefix;
        prefixes[2] = &patchPrefix;

        for (int i = 0; i < 3; ++i)
        {
            const std::string& prefix = *prefixes[i];

            if (prefix.empty())
            {
                errorOut = "route prefix must not be empty";
                return false;
            }

            if (prefix[0] == '/')
            {
                errorOut = "route prefix must not start with '/'";
                return false;
            }

            if (prefix.find("://") != std::string::npos)
            {
                errorOut =
                    "route prefix must be a path, not a URL with a scheme";
                return false;
            }
        }

        if (indexSuffix != ".index")
        {
            errorOut = "index suffix must be \".index\"";
            return false;
        }

        return true;
    }

    std::string CdnRoute::configUrl(
        const std::string& baseUrl,
        const std::string& hashHex) const
    {
        return joinUrl(
            baseUrl, configPrefix + "/" + hexPairPath(hashHex));
    }

    std::string CdnRoute::objectUrl(
        const std::string& baseUrl,
        const std::string& hashHex,
        bool patch,
        bool index) const
    {
        const std::string& prefix = patch ? patchPrefix : objectPrefix;

        std::string relative = prefix + "/" + hexPairPath(hashHex);

        if (index)
            relative += indexSuffix;

        return joinUrl(baseUrl, relative);
    }

    std::string hexPairPath(const std::string& hashHex)
    {
        if (hashHex.size() < 4)
            return hashHex;

        return hashHex.substr(0, 2) + "/" + hashHex.substr(2, 2) +
            "/" + hashHex;
    }

    std::string joinUrl(
        const std::string& baseUrl,
        const std::string& relativePath)
    {
        std::string result = baseUrl;

        while (!result.empty() && result[result.size() - 1] == '/')
            result.erase(result.size() - 1, 1);

        std::string tail = relativePath;

        while (!tail.empty() && tail[0] == '/')
            tail.erase(0, 1);

        return result + "/" + tail;
    }
}
