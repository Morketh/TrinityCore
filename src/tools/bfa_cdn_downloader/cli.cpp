#include "cli.hpp"

#include "../bfa_help_format.hpp"

#include <cstdlib>
#include <sstream>
#include <string>

namespace bfa_cdn_downloader
{
    namespace
    {
        // True when |child| is strictly below |parent|.
        bool pathIsInside(
            const std::string& child,
            const std::string& parent)
        {
            if (parent.empty() || child.size() <= parent.size())
                return false;

            if (child.compare(0, parent.size(), parent) != 0)
                return false;

            if (parent[parent.size() - 1] == '/')
                return true;

            return child[parent.size()] == '/';
        }
    }

    namespace
    {
        bool parsePositiveInt(
            const std::string& text,
            int& valueOut)
        {
            if (text.empty())
                return false;

            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] < '0' || text[i] > '9')
                    return false;
            }

            const long value = std::strtol(text.c_str(), nullptr, 10);

            if (value <= 0 || value > 86400)
                return false;

            valueOut = static_cast<int>(value);
            return true;
        }

        bool parseSize(
            const std::string& text,
            size_t& valueOut)
        {
            if (text.empty())
                return false;

            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] < '0' || text[i] > '9')
                    return false;
            }

            char* end = nullptr;
            const unsigned long long value =
                strtoull(text.c_str(), &end, 10);

            if (end == nullptr || *end != '\0')
                return false;

            valueOut = static_cast<size_t>(value);
            return true;
        }
    }

    std::string cliUsageText(const char* programName)
    {
        static const bfa_tools::HelpEntry options[] =
        {
            { "--exe <path>", "Required. Executable to inspect." },
            { "--output <directory>", "GAME_CLIENT_ROOT: the directory that becomes a WoW client root (default: bfa_cdn_output). Acquisition state goes to <root>/.acquisition unless --work-dir is given." },
            { "--work-dir <directory>", "Acquisition workspace (CDN metadata, indexes, fragments, manifests). Default: <output>/.acquisition." },
            { "--install-dir <directory>", "Materialize a client Data tree from the acquired assets. Optional." },
            { "--casc-seed-data <dir>", "Optional existing local CASC Data directory whose data.NNN and .idx files seed Data/data for reader validation; imported files are marked partial, never complete." },
            { "--casc-storage <dir>", "Build a CascLib-readable local CASC storage (Data/data archives plus 16 V2 bucket indexes) from the acquired data archives. Records are copied verbatim; EKey-prefix collisions abort the build." },
            { "--casc-synthetic-metadata", "With --casc-storage: wrap the five required loose metadata objects (encoding, root, download, install, size) in synthetic 30-byte local headers so the storage can be opened. The header checksum is zeroed (offset-bound value is unavailable)." },
            { "--casc-reconstruct-archive-headers", "With --casc-storage: wrap verified raw-BLTE CDN archive records in a rebuilt 30-byte local header. The payload stays byte-identical, the archive is repacked in plan order, and the checksum is zeroed." },
            { "--jobs <n>", "Parallel fragment transfers (1-64), default 1. Also accepts --jobs=n." },
            { "--tui", "Live progress screen with speed, totals and ETA (falls back to a periodic line when stdout is not a terminal)." },
            { "--headless", "No console output at all; use the exit code and manifest.json." },
            { "--region <region>", "Region row to select from the NGDP tables (default: us)." },
            { "--dry-run", "Resolve and report without downloading assets." },
            { "--with-archives[=N|all]", "Also download data archives and their indices (default: metadata only; N limits the archive count)." },
            { "--with-patch-archives[=N|all]", "Also download patch archives and their indices (default: off)." },
            { "--with-patch-indexes", "Acquire and structurally validate all patch archive indexes without downloading patch payloads." },
            { "--max-archive-fragments=N", "Bound each requested archive to the first N indexed fragments (default: all fragments)." },
            { "--allow-missing", "Treat objects purged from the CDN (HTTP 404 on every candidate host) as warnings instead of failures." },
            { "--timeout <seconds>", "Network timeout (default: 30)." },
            { "--allow-insecure-tls", "Accept unverifiable TLS certs (off by default; recorded in the manifest when used)." },
            { "--verbose", "Detailed diagnostics." },
            { "--help", "This message." },
        };

        const unsigned width = bfa_tools::helpWidth();

        std::ostringstream out;
        out << "Usage: " << programName
            << " --exe <path-to-Wow.exe> [options]\n\n";

        bfa_tools::printWrapped(out, "Discovers the CDN configuration embedded in the supplied executable, resolves the NGDP metadata chain, and downloads integrity-verified assets into the output directory.", width, "");
        out << "\nOptions:\n";
        bfa_tools::printHelpEntries(out, options,
            sizeof(options) / sizeof(options[0]), width);
        out << "\n";
        bfa_tools::printWrapped(out,
            "Exit codes: 0 success, 1 runtime failure, 2 usage error.",
            width, "");
        return out.str();
    }

    CliParseResult parseCliOptions(
        int argc,
        char** argv,
        CliOptions& optionsOut,
        std::string& errorOut)
    {
        optionsOut = CliOptions();
        errorOut.clear();

        for (int i = 1; i < argc; ++i)
        {
            const std::string argument(argv[i]);

            if (argument == "--help" || argument == "-h")
                return CliParseResult::HelpRequested;

            if (argument == "--exe")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--exe requires a path argument";
                    return CliParseResult::Error;
                }

                optionsOut.exePath = argv[++i];
                continue;
            }

            if (argument == "--output")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--output requires a directory argument";
                    return CliParseResult::Error;
                }

                optionsOut.outputDirectory = argv[++i];
                continue;
            }

            if (argument == "--work-dir")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--work-dir requires a directory argument";
                    return CliParseResult::Error;
                }

                optionsOut.workspaceDirectory = argv[++i];
                continue;
            }

            if (argument == "--install-dir")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--install-dir requires a directory argument";
                    return CliParseResult::Error;
                }

                optionsOut.installDirectory = argv[++i];
                continue;
            }

            if (argument == "--casc-seed-data")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--casc-seed-data requires a directory argument";
                    return CliParseResult::Error;
                }

                optionsOut.cascSeedDirectory = argv[++i];
                continue;
            }

            if (argument == "--casc-storage")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--casc-storage requires a directory argument";
                    return CliParseResult::Error;
                }

                optionsOut.cascStorageDirectory = argv[++i];
                continue;
            }

            if (argument == "--casc-synthetic-metadata")
            {
                optionsOut.cascSyntheticMetadata = true;
                continue;
            }

            if (argument == "--casc-reconstruct-archive-headers")
            {
                optionsOut.cascReconstructArchiveHeaders = true;
                continue;
            }

            if (argument == "--tui")
            {
                optionsOut.tui = true;
                continue;
            }

            if (argument == "--headless")
            {
                optionsOut.headless = true;
                continue;
            }

            if (argument == "--jobs")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--jobs requires a count argument";
                    return CliParseResult::Error;
                }

                size_t count = 0;

                if (!parseSize(argv[++i], count))
                {
                    errorOut = "--jobs must be a number";
                    return CliParseResult::Error;
                }

                if (count < 1 || count > 64)
                {
                    errorOut = "--jobs must be between 1 and 64";
                    return CliParseResult::Error;
                }

                optionsOut.jobs = count;
                continue;
            }

            const std::string jobsPrefix = "--jobs=";

            if (argument.compare(0, jobsPrefix.size(), jobsPrefix) == 0)
            {
                size_t count = 0;

                if (!parseSize(argument.substr(jobsPrefix.size()), count) ||
                    count < 1 || count > 64)
                {
                    errorOut = "--jobs must be a number between 1 and 64";
                    return CliParseResult::Error;
                }

                optionsOut.jobs = count;
                continue;
            }

            if (argument == "--region")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--region requires an argument";
                    return CliParseResult::Error;
                }

                optionsOut.region = argv[++i];
                continue;
            }

            if (argument == "--timeout")
            {
                if (i + 1 >= argc)
                {
                    errorOut = "--timeout requires a seconds argument";
                    return CliParseResult::Error;
                }

                if (!parsePositiveInt(argv[++i],
                        optionsOut.timeoutSeconds))
                {
                    errorOut = "--timeout must be a positive integer";
                    return CliParseResult::Error;
                }

                continue;
            }

            if (argument == "--dry-run")
            {
                optionsOut.dryRun = true;
                continue;
            }

            if (argument == "--verbose")
            {
                optionsOut.verbose = true;
                continue;
            }

            if (argument == "--allow-insecure-tls")
            {
                optionsOut.allowInsecureTls = true;
                continue;
            }

            if (argument == "--with-archives")
            {
                optionsOut.archivePolicy = ArchivePolicy::All;
                continue;
            }

            if (argument == "--allow-missing")
            {
                optionsOut.allowMissing = true;
                continue;
            }

            if (argument == "--with-patch-archives")
            {
                optionsOut.patchArchivePolicy = ArchivePolicy::All;
                continue;
            }

            if (argument == "--with-patch-indexes")
            {
                optionsOut.withPatchIndexes = true;
                continue;
            }

            const std::string patchArchivesPrefix =
                "--with-patch-archives=";

            if (argument.compare(
                    0, patchArchivesPrefix.size(),
                    patchArchivesPrefix) == 0)
            {
                const std::string value =
                    argument.substr(patchArchivesPrefix.size());

                if (value == "all")
                {
                    optionsOut.patchArchivePolicy =
                        ArchivePolicy::All;
                    continue;
                }

                size_t count = 0;

                if (!parseSize(value, count) || count == 0)
                {
                    errorOut =
                        "--with-patch-archives expects a positive "
                        "count or 'all'";
                    return CliParseResult::Error;
                }

                optionsOut.patchArchivePolicy =
                    ArchivePolicy::Limited;
                optionsOut.maxPatchArchives = count;
                continue;
            }

            const std::string maxFragmentsPrefix =
                "--max-archive-fragments=";

            if (argument.compare(
                    0, maxFragmentsPrefix.size(),
                    maxFragmentsPrefix) == 0)
            {
                size_t count = 0;

                if (!parseSize(
                        argument.substr(maxFragmentsPrefix.size()),
                        count) || count == 0)
                {
                    errorOut =
                        "--max-archive-fragments expects a positive "
                        "count";
                    return CliParseResult::Error;
                }

                optionsOut.maxArchiveFragments = count;
                continue;
            }

            const std::string withArchivesPrefix = "--with-archives=";

            if (argument.compare(
                    0, withArchivesPrefix.size(),
                    withArchivesPrefix) == 0)
            {
                const std::string value =
                    argument.substr(withArchivesPrefix.size());

                if (value == "all")
                {
                    optionsOut.archivePolicy = ArchivePolicy::All;
                    continue;
                }

                size_t count = 0;

                if (!parseSize(value, count) || count == 0)
                {
                    errorOut =
                        "--with-archives expects a positive count "
                        "or 'all'";
                    return CliParseResult::Error;
                }

                optionsOut.archivePolicy = ArchivePolicy::Limited;
                optionsOut.maxArchives = count;
                continue;
            }

            errorOut = "unknown argument: " + argument;
            return CliParseResult::Error;
        }

        if (optionsOut.exePath.empty())
        {
            errorOut = "--exe <path> is required";
            return CliParseResult::Error;
        }

        if (optionsOut.outputDirectory.empty())
        {
            errorOut = "--output must not be empty";
            return CliParseResult::Error;
        }



        if (optionsOut.tui && optionsOut.headless)
        {
            errorOut = "--tui and --headless are mutually exclusive";
            return CliParseResult::Error;
        }

        // The game root is the install root unless explicitly overridden.
        if (optionsOut.installDirectory.empty())
            optionsOut.installDirectory = optionsOut.outputDirectory;

        // Local CASC storage defaults to the game root whenever the run
        // builds storage.
        if (optionsOut.cascStorageDirectory.empty() &&
            (optionsOut.cascSyntheticMetadata ||
             optionsOut.cascReconstructArchiveHeaders))
        {
            optionsOut.cascStorageDirectory =
                optionsOut.installDirectory;
        }

        const std::string workspace = workspaceRoot(optionsOut);

        if (pathIsInside(optionsOut.installDirectory, workspace))
        {
            errorOut = "--install-dir must not be inside the acquisition "
                "workspace (" + workspace + ")";
            return CliParseResult::Error;
        }

        if (!optionsOut.cascStorageDirectory.empty() &&
            pathIsInside(optionsOut.cascStorageDirectory, workspace))
        {
            errorOut = "--casc-storage must not be inside the acquisition "
                "workspace (" + workspace + ")";
            return CliParseResult::Error;
        }

        return CliParseResult::Ok;
    }

    std::string workspaceRoot(const CliOptions& options)
    {
        if (!options.workspaceDirectory.empty())
            return options.workspaceDirectory;

        std::string root = options.outputDirectory;

        while (!root.empty() && root[root.size() - 1] == '/')
            root.erase(root.size() - 1);

        return root + "/.acquisition";
    }
}
