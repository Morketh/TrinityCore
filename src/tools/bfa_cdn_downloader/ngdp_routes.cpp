#include "ngdp_routes.hpp"

namespace bfa_cdn_downloader
{
    namespace
    {
        std::string hexPairPath(const std::string& hash)
        {
            return hash.substr(0, 2) + "/" + hash.substr(2, 2) +
                "/" + hash;
        }
    }

    std::string metadataObjectUrl(
        const std::string& base,
        const std::string& ekey)
    {
        return base + "/data/" + hexPairPath(ekey);
    }

    std::string dataArchiveIndexUrl(
        const std::string& base,
        const std::string& ekey)
    {
        return base + "/data/" + hexPairPath(ekey) + ".index";
    }

    std::string dataArchivePayloadUrl(
        const std::string& base,
        const std::string& ekey)
    {
        return base + "/data/" + hexPairPath(ekey);
    }

    std::string looseFileIndexUrl(
        const std::string& base,
        const std::string& ckey)
    {
        return base + "/data/" + hexPairPath(ckey) + ".index";
    }

    std::string loosePatchIndexUrl(
        const std::string& base,
        const std::string& ckey)
    {
        return base + "/patch/" + hexPairPath(ckey) + ".index";
    }

    std::string patchArchiveIndexUrl(
        const std::string& base,
        const std::string& ekey)
    {
        return base + "/patch/" + hexPairPath(ekey) + ".index";
    }

    std::string patchArchivePayloadUrl(
        const std::string& base,
        const std::string& ekey)
    {
        return base + "/patch/" + hexPairPath(ekey);
    }
}
