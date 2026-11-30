#pragma once

namespace tools
{
    // Tool identity. The branch and its release tag decide which client this
    // tool is compatible with, so the tool name carries no product prefix and
    // the client version is reported instead.
    const char kToolName[] = "cdn_downloader";
    const char kToolVersion[] = "1.0";

    // Client this branch's tooling targets. Shown by --version and in the
    // usage header so an operator can tell which game build the tool serves.
    const char kClientVersion[] = "11.2.5.63704";
}
