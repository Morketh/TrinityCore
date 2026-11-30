#include "cdn_endpoint.hpp"

#include <cstdio>

namespace cdn_downloader
{
    namespace
    {
        bool isTemplateChar(unsigned char value)
        {
            if ((value >= 'a' && value <= 'z') ||
                (value >= 'A' && value <= 'Z') ||
                (value >= '0' && value <= '9'))
            {
                return true;
            }

            switch (value)
            {
                case '.':
                case '-':
                case '_':
                case '/':
                case ':':
                case '%':
                    return true;
                default:
                    break;
            }

            return false;
        }

        bool allDigits(const std::string& text)
        {
            if (text.empty())
                return false;

            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] < '0' || text[i] > '9')
                    return false;
            }

            return true;
        }

        size_t countConversions(
            const std::string& text,
            const char* pattern)
        {
            const std::string needle(pattern);
            size_t count = 0;
            size_t position = 0;

            while ((position = text.find(needle, position)) !=
                std::string::npos)
            {
                ++count;
                position += needle.size();
            }

            return count;
        }

        // The build number immediately precedes the first conversion in the
        // object template (".../63704/%s/%s/%s").
        std::string buildIdFromTemplate(const std::string& text)
        {
            const size_t conversion = text.find("%s");

            if (conversion == std::string::npos)
                return std::string();

            const size_t slash = text.rfind('/', conversion);

            if (slash == std::string::npos)
                return std::string();

            const size_t previousSlash =
                text.rfind('/', slash == 0 ? 0 : slash - 1);

            if (previousSlash == std::string::npos)
                return std::string();

            const std::string candidate = text.substr(
                previousSlash + 1, slash - previousSlash - 1);

            if (allDigits(candidate) &&
                candidate.size() >= 4 && candidate.size() <= 6)
            {
                return candidate;
            }

            return std::string();
        }

        std::string stripScheme(const std::string& value)
        {
            if (value.compare(0, 7, "http://") == 0)
                return value.substr(7);

            if (value.compare(0, 8, "https://") == 0)
                return value.substr(8);

            return value;
        }
    }

    bool validateObjectTemplate(
        const std::string& text,
        std::string& errorOut)
    {
        errorOut.clear();

        if (text.find("://") == std::string::npos)
        {
            errorOut = "object template has no scheme";
            return false;
        }

        const size_t conversions = countConversions(text, "%s");

        if (conversions != 3)
        {
            char detail[128];
            std::snprintf(
                detail, sizeof(detail),
                "object template needs exactly 3 conversions, found %zu",
                conversions);
            errorOut = detail;
            return false;
        }

        if (text.find("%c") != std::string::npos)
        {
            errorOut = "object template must not use character conversions";
            return false;
        }

        return true;
    }

    bool validateConfigTemplate(
        const std::string& text,
        std::string& errorOut)
    {
        errorOut.clear();

        if (text.find("://") == std::string::npos)
        {
            errorOut = "config template has no scheme";
            return false;
        }

        if (text.find("/config/%c%c/%c%c/%s") == std::string::npos)
        {
            errorOut =
                "config template does not carry the expected "
                "/config/%c%c/%c%c/%s shape";
            return false;
        }

        if (countConversions(text, "%s") != 3)
        {
            errorOut = "config template needs 3 string conversions";
            return false;
        }

        if (countConversions(text, "%c") != 4)
        {
            errorOut = "config template needs 4 character conversions";
            return false;
        }

        return true;
    }

    bool expandTemplate(
        const std::string& templ,
        const std::vector<std::string>& args,
        const std::string& nibbles,
        std::string& urlOut,
        std::string& errorOut)
    {
        urlOut.assign(templ);
        size_t cursor = 0;
        size_t argIndex = 0;
        size_t nibbleIndex = 0;

        while ((cursor = urlOut.find('%', cursor)) != std::string::npos)
        {
            if (cursor + 1 >= urlOut.size())
                break;

            const char kind = urlOut[cursor + 1];

            if (kind == 's')
            {
                if (argIndex >= args.size())
                {
                    errorOut = "template has more conversions than arguments";
                    return false;
                }

                urlOut.replace(cursor, 2, args[argIndex]);
                cursor += args[argIndex].size();
                ++argIndex;
                continue;
            }

            if (kind == 'c')
            {
                if (nibbleIndex >= nibbles.size())
                {
                    errorOut = "template needs more hash digits than supplied";
                    return false;
                }

                urlOut.replace(
                    cursor, 2, std::string(1, nibbles[nibbleIndex]));
                ++cursor;
                ++nibbleIndex;
                continue;
            }

            errorOut = "unsupported conversion in template";
            return false;
        }

        if (argIndex != args.size() || nibbleIndex != nibbles.size())
        {
            errorOut = "template conversions do not match the supplied values";
            return false;
        }

        return true;
    }

    bool expandConfigUrl(
        const std::string& configTemplate,
        const std::string& hostOrBase,
        const std::string& pathName,
        const std::string& hashHex,
        std::string& urlOut,
        std::string& errorOut)
    {
        urlOut.clear();

        if (!validateConfigTemplate(configTemplate, errorOut))
            return false;

        if (hashHex.size() < 4 || hashHex.size() != 32)
        {
            errorOut = "config expansion needs a 32-character hash";
            return false;
        }

        if (pathName.empty())
        {
            errorOut = "config expansion needs a content path";
            return false;
        }

        std::vector<std::string> args;
        args.push_back(stripScheme(hostOrBase));
        args.push_back(pathName);
        args.push_back(hashHex);

        return expandTemplate(
            configTemplate, args, hashHex.substr(0, 4), urlOut, errorOut);
    }

    bool expandObjectUrl(
        const std::string& objectTemplate,
        const std::string& pathName,
        const std::string& hashHex,
        std::string& urlOut,
        std::string& errorOut)
    {
        urlOut.clear();

        if (!validateObjectTemplate(objectTemplate, errorOut))
            return false;

        if (hashHex.size() != 32)
        {
            errorOut = "object expansion needs a 32-character hash";
            return false;
        }

        std::vector<std::string> args;
        args.push_back(pathName);
        args.push_back(hashHex.substr(0, 2) + "/" + hashHex.substr(2, 2));
        args.push_back(hashHex);

        return expandTemplate(objectTemplate, args, std::string(), urlOut,
            errorOut);
    }

    EndpointScanStatus scanCdnEndpoints(
        const std::vector<uint8_t>& image,
        CdnEndpointProfile& profileOut,
        std::string& detailOut)
    {
        profileOut = CdnEndpointProfile();
        detailOut.clear();

        bool sawTemplateLike = false;
        std::string rejected;

        size_t index = 0;

        while (index < image.size())
        {
            if (image[index] != 'h')
            {
                ++index;
                continue;
            }

            const bool schemeStart =
                (index + 8 < image.size() &&
                    std::string(
                        reinterpret_cast<const char*>(image.data() + index),
                        7) == "http://") ||
                (index + 9 < image.size() &&
                    std::string(
                        reinterpret_cast<const char*>(image.data() + index),
                        8) == "https://");

            if (!schemeStart)
            {
                ++index;
                continue;
            }

            size_t end = index;

            while (end < image.size() &&
                isTemplateChar(image[end]) && end - index < 300)
            {
                ++end;
            }

            const std::string text(
                reinterpret_cast<const char*>(image.data() + index),
                end - index);

            index = end;

            if (text.size() < 12)
                continue;

            if (text.find("%s") != std::string::npos)
            {
                sawTemplateLike = true;

                if (text.find("/config/%c%c/%c%c/%s") != std::string::npos)
                {
                    std::string error;

                    if (validateConfigTemplate(text, error) &&
                        profileOut.configBaseTemplate.empty())
                    {
                        profileOut.configBaseTemplate = text;
                    }

                    continue;
                }

                std::string error;

                if (validateObjectTemplate(text, error) &&
                    profileOut.objectBaseTemplate.empty())
                {
                    profileOut.objectBaseTemplate = text;

                    if (profileOut.buildId.empty())
                        profileOut.buildId = buildIdFromTemplate(text);
                }
                else
                {
                    if (rejected.empty())
                        rejected = text + ": " + error;
                }

                continue;
            }

            const size_t versions = text.find("/versions/");
            const size_t cdns = text.find("/cdns/");

            if (versions != std::string::npos)
            {
                const std::string build = text.substr(versions + 10);

                if (allDigits(build) && profileOut.versionsUrl.empty())
                {
                    profileOut.versionsUrl = text;
                    profileOut.hasLegacyDiscovery = true;
                }
                else
                {
                    sawTemplateLike = true;
                    rejected = text + ": versions suffix is not a build id";
                }

                continue;
            }

            if (cdns != std::string::npos)
            {
                const std::string build = text.substr(cdns + 6);

                if (allDigits(build) && profileOut.cdnsUrl.empty())
                {
                    profileOut.cdnsUrl = text;
                    profileOut.hasLegacyDiscovery = true;
                }
                else
                {
                    sawTemplateLike = true;
                    rejected = text + ": cdns suffix is not a build id";
                }
            }
        }

        const bool foundTemplate =
            !profileOut.objectBaseTemplate.empty() ||
            !profileOut.configBaseTemplate.empty();
        const bool foundLegacy =
            !profileOut.versionsUrl.empty() || !profileOut.cdnsUrl.empty();

        if (foundTemplate || foundLegacy)
        {
            if (!profileOut.hasLegacyDiscovery)
                profileOut.hasLegacyDiscovery = false;

            return EndpointScanStatus::Found;
        }

        if (sawTemplateLike)
        {
            detailOut = rejected;

            if (detailOut.empty())
                detailOut = "endpoint-like strings present but unusable";

            return EndpointScanStatus::Malformed;
        }

        detailOut =
            "no endpoint template, versions URL or cdns URL found in the "
            "image";
        return EndpointScanStatus::Missing;
    }
}
