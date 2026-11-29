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

    struct CliOptions;

    // Acquisition workspace for a run: explicit --work-dir, else a hidden
    // directory inside the game root.
    std::string workspaceRoot(const CliOptions& options);

    struct CliOptions
    {
        std::string exePath;
        std::string outputDirectory;      // GAME_CLIENT_ROOT
        std::string workspaceDirectory;   // acquisition state (default: <root>/.acquisition)
        std::string installDirectory;
        std::string cascSeedDirectory;
        std::string cascStorageDirectory;
        bool cascSyntheticMetadata;
        bool cascReconstructArchiveHeaders;
        std::string region;
        bool dryRun;
        bool verbose;
        bool allowInsecureTls;
        bool allowMissing;
        int timeoutSeconds;
        ArchivePolicy archivePolicy;
        size_t maxArchives;
        ArchivePolicy patchArchivePolicy;
        size_t maxPatchArchives;
        bool withPatchIndexes;
        size_t maxArchiveFragments;
        size_t jobs;
        bool tui;
        bool headless;

        CliOptions()
            : outputDirectory("bfa_cdn_output"),
              installDirectory(),
              cascSeedDirectory(),
              cascSyntheticMetadata(false),
              cascReconstructArchiveHeaders(false),
              region("us"),
              dryRun(false),
              verbose(false),
              allowInsecureTls(false),
              allowMissing(false),
              timeoutSeconds(30),
              archivePolicy(ArchivePolicy::None),
              maxArchives(0),
              patchArchivePolicy(ArchivePolicy::None),
              maxPatchArchives(0),
              withPatchIndexes(false),
              maxArchiveFragments(0),
              jobs(1),
              tui(false),
              headless(false)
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
