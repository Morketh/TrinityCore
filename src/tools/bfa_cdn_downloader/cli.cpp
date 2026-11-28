#include "cli.hpp"

#include <cstdlib>
#include <string>

namespace bfa_cdn_downloader
{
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
        std::string usage;
        usage += "Usage: ";
        usage += programName;
        usage += " --exe <path-to-Wow.exe> [options]\n";
        usage += "\n";
        usage += "Discovers the CDN configuration embedded in the supplied\n";
        usage += "executable, resolves the NGDP metadata chain, and downloads\n";
        usage += "integrity-verified assets into the output directory.\n";
        usage += "\n";
        usage += "Options:\n";
        usage += "  --exe <path>            Required. Executable to inspect.\n";
        usage += "  --output <directory>    Destination for downloaded assets\n";
        usage += "                          (default: bfa_cdn_output).\n";
        usage += "  --region <region>       Region row to select from the NGDP\n";
        usage += "                          tables (default: us).\n";
        usage += "  --dry-run               Resolve and report without\n";
        usage += "                          downloading assets.\n";
        usage += "  --with-archives[=N|all] Also download data archives and\n";
        usage += "                          their indices (default: metadata\n";
        usage += "                          only; N limits the archive count).\n";
        usage += "  --with-patch-archives[=N|all]\n";
        usage += "                          Also download patch archives and\n";
        usage += "                          their indices (default: off).\n";
        usage += "  --allow-missing         Treat objects purged from the CDN\n";
        usage += "                          (HTTP 404 on every candidate host)\n";
        usage += "                          as warnings instead of failures.\n";
        usage += "  --timeout <seconds>     Network timeout (default: 30).\n";
        usage += "  --allow-insecure-tls    Accept unverifiable TLS certs\n";
        usage += "                          (off by default; recorded in the\n";
        usage += "                          manifest when used).\n";
        usage += "  --verbose               Detailed diagnostics.\n";
        usage += "  --help                  This message.\n";
        usage += "\n";
        usage += "Exit codes: 0 success, 1 runtime failure, 2 usage error.\n";
        return usage;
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

        return CliParseResult::Ok;
    }
}
