#pragma once

#include <string>

namespace bfa_cdn_downloader
{
    // Builds the verified NGDP URL classes. `base` is
    // http://<host>/<cdn-path> without a trailing slash.
    std::string metadataObjectUrl(
        const std::string& base,
        const std::string& ekey);

    std::string dataArchiveIndexUrl(
        const std::string& base,
        const std::string& ekey);

    std::string dataArchivePayloadUrl(
        const std::string& base,
        const std::string& ekey);

    std::string looseFileIndexUrl(
        const std::string& base,
        const std::string& ckey);

    std::string loosePatchIndexUrl(
        const std::string& base,
        const std::string& ckey);

    std::string patchArchiveIndexUrl(
        const std::string& base,
        const std::string& ekey);

    std::string patchArchivePayloadUrl(
        const std::string& base,
        const std::string& ekey);
}
