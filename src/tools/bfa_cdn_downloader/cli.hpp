#pragma once

#include <cstddef>
#include <string>

namespace bfa_cdn_downloader
{
    enum class ArchivePolicy
    {
        None,
        Limited,
        All
    };

    struct CliOptions
    {
        std::string exePath;
        std::string outputDirectory;
        std::string region;
        bool dryRun;
        bool verbose;
        bool allowInsecureTls;
        int timeoutSeconds;
        ArchivePolicy archivePolicy;
        size_t maxArchives;

        CliOptions()
            : outputDirectory("bfa_cdn_output"),
              region("us"),
              dryRun(false),
              verbose(false),
              allowInsecureTls(false),
              timeoutSeconds(30),
              archivePolicy(ArchivePolicy::None),
              maxArchives(0)
        {
        }
    };

    enum class CliParseResult
    {
        Ok,
        HelpRequested,
        Error
    };

    CliParseResult parseCliOptions(
        int argc,
        char** argv,
        CliOptions& optionsOut,
        std::string& errorOut);

    std::string cliUsageText(const char* programName);
}
