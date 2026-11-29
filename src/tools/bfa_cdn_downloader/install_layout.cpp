#include "install_layout.hpp"

#include "casc_storage.hpp"
#include "file_backend.hpp"

#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

namespace bfa_cdn_downloader
{
    namespace
    {
        std::string baseName(const std::string& path)
        {
            const size_t slash = path.find_last_of("/\\");

            if (slash == std::string::npos)
                return path;

            return path.substr(slash + 1);
        }

        bool startsWith(const std::string& text, const std::string& prefix)
        {
            return text.compare(0, prefix.size(), prefix) == 0;
        }

        bool endsWith(const std::string& text, const std::string& suffix)
        {
            if (suffix.size() > text.size())
                return false;

            return text.compare(
                text.size() - suffix.size(), suffix.size(), suffix) == 0;
        }

        std::string hexPairPathFromHash(const std::string& hash)
        {
            if (hash.size() < 4)
                return hash;

            return hash.substr(0, 2) + "/" + hash.substr(2, 2);
        }

        bool isTerminalSuccess(FileStatus status)
        {
            if (status == FileStatus::Downloaded)
                return true;

            if (status == FileStatus::SkippedExisting)
                return true;

            return false;
        }

        std::string installRelativeFor(
            const ManifestFileEntry& file)
        {
            const std::string name = baseName(file.relativeOutputPath);

            if (file.logicalName == "build-config" ||
                file.logicalName == "cdn-config")
            {
                if (startsWith(file.relativeOutputPath, "cdn/config/"))
                {
                    return "Data/config/" + file.relativeOutputPath.substr(
                        11);
                }

                return "Data/config/" +
                    hexPairPathFromHash(file.ckey) + "/" + name;
            }

            if (file.logicalName == "file-index" ||
                file.logicalName == "patch-file-index" ||
                startsWith(file.logicalName, "archive-index-") ||
                startsWith(file.logicalName, "patch-archive-index-") ||
                endsWith(file.relativeOutputPath, ".index"))
            {
                if (endsWith(name, ".index"))
                    return "Data/indices/" + name;

                return "Data/indices/" + name + ".index";
            }

            // CDN archive payloads stay in the acquisition workspace: a
            // client root holds local CASC archives (data.NNN), not the
            // CDN-hash-named transfers.
            if (startsWith(file.logicalName, "archive-"))
                return std::string();

            if (startsWith(file.logicalName, "patch-archive-"))
                return std::string();

            // Decoded metadata is represented by the build/CDN config
            // files and by the decoded root/encoding/install/download/
            // size objects. Encoded metadata is preserved separately so
            // it cannot be mistaken for a CASC archive payload.
            if (startsWith(file.logicalName, "root") ||
                startsWith(file.logicalName, "encoding") ||
                startsWith(file.logicalName, "install") ||
                startsWith(file.logicalName, "download") ||
                startsWith(file.logicalName, "size"))
            {
                if (startsWith(file.relativeOutputPath, "cdn/config/"))
                    return "Data/config/" + file.relativeOutputPath.substr(
                        11);

                if (startsWith(file.relativeOutputPath, "cdn/data/"))
                    return "Data/config/encoded/" +
                        file.relativeOutputPath.substr(9);
            }

            return std::string();
        }

        std::string objectClassFor(const ManifestFileEntry& file)
        {
            if (file.logicalName == "build-config" ||
                file.logicalName == "cdn-config")
                return "config";

            if (file.logicalName == "file-index" ||
                file.logicalName == "patch-file-index")
                return "loose-index";

            if (startsWith(file.logicalName, "archive-index-"))
                return "data-index";

            if (startsWith(file.logicalName, "patch-archive-index-"))
                return "patch-index";

            if (startsWith(file.logicalName, "archive-"))
                return "data-archive";

            if (startsWith(file.logicalName, "patch-archive-"))
                return "patch-archive";

            if (startsWith(file.logicalName, "root") ||
                startsWith(file.logicalName, "encoding") ||
                startsWith(file.logicalName, "install") ||
                startsWith(file.logicalName, "download") ||
                startsWith(file.logicalName, "size"))
                return "metadata";

            return "unknown";
        }

        bool copyOrReuseFile(
            const std::string& source,
            const std::string& target,
            long long& bytesOut,
            bool& reusedOut,
            std::string& errorOut)
        {
            const long long sourceSize = fileSize(source);

            if (sourceSize < 0)
            {
                errorOut = "install source is missing: " + source;
                return false;
            }

            const long long targetSize = fileSize(target);

            if (targetSize == sourceSize)
            {
                bytesOut = targetSize;
                reusedOut = true;
                return true;
            }

            if (!makeParentDirectories(target, errorOut))
                return false;

            const std::string temporary = target + ".install-tmp";

            std::ifstream in(source.c_str(), std::ios::binary);
            std::ofstream out(temporary.c_str(),
                std::ios::binary | std::ios::trunc);

            if (!in.is_open() || !out.is_open())
            {
                errorOut = "could not open install copy streams";
                return false;
            }

            char buffer[65536];
            unsigned long long total = 0;

            while (in.good())
            {
                in.read(buffer, sizeof(buffer));
                const std::streamsize got = in.gcount();

                if (got > 0)
                {
                    out.write(buffer, got);
                    total += static_cast<unsigned long long>(got);
                }
            }

            out.close();

            if (!out.good())
            {
                errorOut = "install copy write failed";
                removeFileIfExists(temporary, errorOut);
                return false;
            }

            if (total != static_cast<unsigned long long>(sourceSize))
            {
                errorOut = "install copy length mismatch";
                removeFileIfExists(temporary, errorOut);
                return false;
            }

            if (!renameReplace(temporary, target, errorOut))
            {
                removeFileIfExists(temporary, errorOut);
                return false;
            }

            bytesOut = sourceSize;
            reusedOut = false;
            return true;
        }

        bool hardLinkOrCopy(
            const std::string& source,
            const std::string& target,
            long long& bytesOut,
            bool& reusedOut,
            std::string& errorOut)
        {
            const long long sourceSize = fileSize(source);

            if (sourceSize < 0)
            {
                errorOut = "seed source is missing: " + source;
                return false;
            }

            const long long targetSize = fileSize(target);

            if (targetSize == sourceSize)
            {
                bytesOut = targetSize;
                reusedOut = true;
                return true;
            }

            if (!makeParentDirectories(target, errorOut))
                return false;

#if !defined(_WIN32)
            removeFileIfExists(target, errorOut);

            if (::link(source.c_str(), target.c_str()) == 0)
            {
                bytesOut = sourceSize;
                reusedOut = false;
                return true;
            }
#endif

            return copyOrReuseFile(
                source, target, bytesOut, reusedOut, errorOut);
        }

        void appendInstallFile(
            InstallResult& installOut,
            const ManifestFileEntry& file,
            const std::string& installRelative,
            const std::string& status,
            long long bytes)
        {
            InstallFileEntry entry;
            entry.objectClass = objectClassFor(file);
            entry.logicalName = file.logicalName;
            entry.sourceRelative = file.relativeOutputPath;
            entry.installRelative = installRelative;
            entry.status = status;
            entry.verification =
                verificationLevelName(file.verification);
            entry.bytes = bytes;
            entry.detail = file.detail;
            installOut.files.push_back(entry);
        }

        // Places the supplied client executable at the game root. An
        // existing file is reused only when it has the same size; a
        // different file is reported, never overwritten.
        bool installExecutable(
            const CliOptions& options,
            InstallResult& installOut,
            std::string& errorOut)
        {
            if (options.exePath.empty())
                return true;

            const std::string name = baseName(options.exePath);

            if (name.empty())
            {
                errorOut = "--exe has no file name";
                return false;
            }

            const std::string target = joinPath(
                options.installDirectory, name);
            const long long sourceSize = fileSize(options.exePath);

            if (sourceSize < 0)
            {
                errorOut = "client executable is missing: " +
                    options.exePath;
                return false;
            }

            const long long targetSize = fileSize(target);

            if (targetSize >= 0 && targetSize != sourceSize)
            {
                errorOut = "refusing to overwrite a different file at " +
                    target;
                return false;
            }

            long long bytes = 0;
            bool reused = false;

            if (!copyOrReuseFile(
                    options.exePath, target, bytes, reused, errorOut))
                return false;

            InstallFileEntry entry;
            entry.objectClass = "client-executable";
            entry.logicalName = "executable";
            entry.sourceRelative = options.exePath;
            entry.installRelative = name;
            entry.status = reused ? "reused" : "installed";
            entry.bytes = bytes;
            installOut.files.push_back(entry);
            return true;
        }

        bool writeBuildInfo(
            const CliOptions& options,
            const SessionResult& result,
            std::string& errorOut)
        {
            const std::string path = joinPath(
                options.installDirectory, ".build.info");
            const std::string text = renderBuildInfoText(result);

            if (pathExists(path))
            {
                std::vector<uint8_t> existing;

                if (readFileWhole(path, existing, errorOut))
                {
                    const std::string old(
                        existing.begin(), existing.end());

                    if (old == text)
                        return true;
                }
            }

            std::vector<uint8_t> bytes(text.begin(), text.end());
            return writeFileWhole(path, bytes, errorOut);
        }

        void seedLocalCasc(
            const CliOptions& options,
            InstallResult& installOut,
            std::string& errorOut)
        {
            if (options.cascSeedDirectory.empty())
                return;

            const std::string sourceData = joinPath(
                options.cascSeedDirectory, "Data/data");
            const std::string targetData = joinPath(
                options.installDirectory, "Data/data");

            if (!makeDirectoriesRecursive(targetData, errorOut))
                return;

#if defined(_WIN32)
            const std::string pattern = joinPath(sourceData, "*");
            WIN32_FIND_DATAA data;
            HANDLE find = FindFirstFileA(pattern.c_str(), &data);

            if (find == INVALID_HANDLE_VALUE)
            {
                errorOut = "could not enumerate CASC seed directory";
                return;
            }

            do
            {
                if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    continue;

                const std::string name = data.cFileName;
                const std::string source = joinPath(sourceData, name);
                const std::string target = joinPath(targetData, name);
                long long bytes = 0;
                bool reused = false;

                if (!hardLinkOrCopy(
                        source, target, bytes, reused, errorOut))
                    return;

                InstallFileEntry entry;
                entry.objectClass = "local-casc-archive";
                entry.logicalName = name;
                entry.sourceRelative = "seed/Data/data/" + name;
                entry.installRelative = "Data/data/" + name;
                entry.status = reused ? "reused-seed" : "imported-seed";
                entry.bytes = bytes;
                installOut.files.push_back(entry);
                ++installOut.importedSeedFiles;
                installOut.installedBytes +=
                    static_cast<unsigned long long>(bytes);
            }
            while (FindNextFileA(find, &data));

            FindClose(find);
#else
            DIR* directory = opendir(sourceData.c_str());

            if (directory == nullptr)
            {
                errorOut = "could not enumerate CASC seed directory";
                return;
            }

            struct dirent* item = nullptr;

            while ((item = readdir(directory)) != nullptr)
            {
                const std::string name(item->d_name);

                if (name == "." || name == "..")
                    continue;

                const std::string source = joinPath(sourceData, name);

                if (fileSize(source) < 0)
                    continue;

                const std::string target = joinPath(targetData, name);
                long long bytes = 0;
                bool reused = false;

                if (!hardLinkOrCopy(
                        source, target, bytes, reused, errorOut))
                {
                    closedir(directory);
                    return;
                }

                InstallFileEntry entry;
                entry.objectClass = "local-casc-archive";
                entry.logicalName = name;
                entry.sourceRelative = "seed/Data/data/" + name;
                entry.installRelative = "Data/data/" + name;
                if (reused)
                    entry.status = "reused-seed";
                else
                    entry.status = "imported-seed";
                entry.bytes = bytes;
                installOut.files.push_back(entry);
                ++installOut.importedSeedFiles;
                installOut.installedBytes +=
                    static_cast<unsigned long long>(bytes);
            }

            closedir(directory);
#endif
        }

        void evaluateCompleteness(
            const SessionResult& result,
            InstallResult& installOut)
        {
            size_t metadataExpected = 0;
            size_t metadataDone = 0;
            size_t looseExpected = 0;
            size_t looseDone = 0;
            size_t dataIndexExpected =
                result.cdnConfig.archives.size();
            size_t dataIndexDone = 0;
            size_t patchIndexExpected =
                result.cdnConfig.patchArchives.size();
            size_t patchIndexDone = 0;
            size_t dataDone = 0;
            size_t patchDone = 0;

            for (size_t i = 0; i < result.files.size(); ++i)
            {
                const ManifestFileEntry& file = result.files[i];
                const bool success = isTerminalSuccess(file.status);

                if (file.logicalName == "build-config" ||
                    file.logicalName == "cdn-config" ||
                    file.logicalName == "root" ||
                    file.logicalName == "encoding" ||
                    file.logicalName == "install" ||
                    file.logicalName == "download" ||
                    file.logicalName == "size")
                {
                    if (startsWith(file.relativeOutputPath, "cdn/config/"))
                    {
                        ++metadataExpected;

                        if (success)
                            ++metadataDone;
                    }
                }

                if (file.logicalName == "file-index" ||
                    file.logicalName == "patch-file-index")
                {
                    ++looseExpected;

                    if (success)
                        ++looseDone;
                }

                if (startsWith(file.logicalName, "archive-index-") &&
                    success)
                    ++dataIndexDone;

                if (startsWith(file.logicalName,
                        "patch-archive-index-") && success)
                    ++patchIndexDone;

                if (startsWith(file.logicalName, "archive-") &&
                    !startsWith(file.logicalName, "archive-index-") &&
                    success)
                    ++dataDone;

                if (startsWith(file.logicalName, "patch-archive-") &&
                    !startsWith(file.logicalName,
                        "patch-archive-index-") && success)
                    ++patchDone;
            }

            installOut.metadataComplete =
                metadataExpected > 0 && metadataDone == metadataExpected;
            installOut.looseIndexesComplete =
                looseExpected > 0 && looseDone == looseExpected;
            installOut.archiveIndexesComplete =
                dataIndexExpected > 0 &&
                dataIndexDone == dataIndexExpected &&
                patchIndexDone == patchIndexExpected;
            // CDN archive transfers are workspace state; a game root is
            // complete without them, but a failed run must not claim
            // completeness.
            installOut.dataArchivesComplete = !result.requiredFailure;
            installOut.patchArchivesComplete = !result.requiredFailure;

            installOut.metadataInstalled = metadataDone;
            installOut.looseIndexesInstalled = looseDone;
            installOut.archiveIndexesInstalled =
                dataIndexDone + patchIndexDone;
            installOut.dataArchivesInstalled = dataDone;
            installOut.patchArchivesInstalled = patchDone;

            if (result.requiredFailure)
                installOut.state = "failed";
            else if (installOut.metadataComplete &&
                installOut.looseIndexesComplete &&
                installOut.archiveIndexesComplete &&
                installOut.dataArchivesComplete &&
                installOut.patchArchivesComplete &&
                installOut.importedSeedFiles == 0)
                installOut.state = "complete";
            else
                installOut.state = "partial";
        }

        std::string jsonEscape(const std::string& text)
        {
            std::ostringstream out;

            for (size_t i = 0; i < text.size(); ++i)
            {
                const unsigned char c =
                    static_cast<unsigned char>(text[i]);

                if (c == '"' || c == '\\')
                {
                    out << '\\' << static_cast<char>(c);
                }
                else if (c == '\n')
                {
                    out << "\\n";
                }
                else if (c == '\r')
                {
                    out << "\\r";
                }
                else if (c == '\t')
                {
                    out << "\\t";
                }
                else if (c < 0x20)
                {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer),
                        "\\u%04x", static_cast<unsigned>(c));
                    out << buffer;
                }
                else
                {
                    out << static_cast<char>(c);
                }
            }

            return out.str();
        }
    }

    bool materializeInstallation(
        const CliOptions& options,
        const SessionResult& result,
        InstallResult& installOut,
        std::string& errorOut)
    {
        installOut = InstallResult();

        if (options.installDirectory.empty())
            return true;

        installOut.enabled = true;
        installOut.rootDirectory = options.installDirectory;

        // A dry run reports what would be installed and writes nothing.
        if (options.dryRun)
        {
            installOut.state = "dry-run";
            return true;
        }

        if (!result.discoverySucceeded ||
            !result.metadataChainResolved)
        {
            installOut.state = "failed";
            errorOut =
                "installation requires a resolved metadata chain";
            return false;
        }

        if (!makeDirectoriesRecursive(
                options.installDirectory, errorOut))
        {
            installOut.state = "failed";
            return false;
        }

        if (!makeDirectoriesRecursive(
                joinPath(options.installDirectory, "Data/config"),
                errorOut) ||
            !makeDirectoriesRecursive(
                joinPath(options.installDirectory, "Data/indices"),
                errorOut) ||
            !makeDirectoriesRecursive(
                joinPath(options.installDirectory, "Data/data"),
                errorOut) ||
            !makeDirectoriesRecursive(
                joinPath(options.installDirectory, "Data/patch"),
                errorOut))
        {
            installOut.state = "failed";
            return false;
        }

        if (!writeBuildInfo(options, result, errorOut))
        {
            installOut.state = "failed";
            return false;
        }

        if (!installExecutable(options, installOut, errorOut))
        {
            installOut.state = "failed";
            return false;
        }

        for (size_t i = 0; i < result.files.size(); ++i)
        {
            const ManifestFileEntry& file = result.files[i];
            const std::string targetRelative =
                installRelativeFor(file);

            if (targetRelative.empty())
            {
                appendInstallFile(
                    installOut, file, std::string(),
                    "not-installable", file.actualSize);
                continue;
            }

            if (file.status == FileStatus::DryRun ||
                file.status == FileStatus::Failed ||
                file.status == FileStatus::Partial)
            {
                appendInstallFile(
                    installOut, file, targetRelative,
                    std::string("skipped-") +
                        fileStatusName(file.status),
                    file.actualSize);
                continue;
            }

            const std::string source = joinPath(
                workspaceRoot(options), file.relativeOutputPath);
            const std::string target = joinPath(
                options.installDirectory, targetRelative);
            long long bytes = 0;
            bool reused = false;

            if (!copyOrReuseFile(
                    source, target, bytes, reused, errorOut))
            {
                appendInstallFile(
                    installOut, file, targetRelative,
                    "failed", file.actualSize);
                installOut.state = "failed";
                return false;
            }

            appendInstallFile(
                installOut, file, targetRelative,
                reused ? "reused" : "installed", bytes);
            installOut.installedBytes +=
                static_cast<unsigned long long>(bytes);
        }

        std::set<std::string> encodedMetadataSeen;

        for (size_t i = 0; i < result.files.size(); ++i)
        {
            const ManifestFileEntry& file = result.files[i];

            if (file.ekey.empty())
                continue;

            if (!startsWith(file.logicalName, "root") &&
                !startsWith(file.logicalName, "encoding") &&
                !startsWith(file.logicalName, "install") &&
                !startsWith(file.logicalName, "download") &&
                !startsWith(file.logicalName, "size"))
                continue;

            if (encodedMetadataSeen.find(file.ekey) !=
                encodedMetadataSeen.end())
                continue;

            encodedMetadataSeen.insert(file.ekey);

            const std::string sourceRelative =
                "cdn/data/" + hexPairPathFromHash(file.ekey) +
                "/" + file.ekey;
            const std::string source = joinPath(
                workspaceRoot(options), sourceRelative);

            if (!pathExists(source))
                continue;

            const std::string targetRelative =
                "Data/config/encoded/" +
                hexPairPathFromHash(file.ekey) + "/" + file.ekey;
            const std::string target = joinPath(
                options.installDirectory, targetRelative);
            long long bytes = 0;
            bool reused = false;

            if (!copyOrReuseFile(
                    source, target, bytes, reused, errorOut))
            {
                installOut.state = "failed";
                return false;
            }

            InstallFileEntry entry;
            entry.objectClass = "metadata-encoded";
            entry.logicalName = file.logicalName;
            entry.sourceRelative = sourceRelative;
            entry.installRelative = targetRelative;
            if (reused)
                entry.status = "reused";
            else
                entry.status = "installed";
            entry.verification =
                verificationLevelName(file.verification);
            entry.bytes = bytes;
            installOut.files.push_back(entry);
            installOut.installedBytes +=
                static_cast<unsigned long long>(bytes);
        }

        seedLocalCasc(options, installOut, errorOut);

        if (!errorOut.empty() && installOut.state == "failed")
            return false;

        evaluateCompleteness(result, installOut);

        return installOut.state != "failed";
    }

    std::string renderInstallationManifest(
        const CliOptions& options,
        const SessionResult& result,
        const InstallResult& install,
        const std::string& timestampUtc)
    {
        (void)options;
        std::ostringstream json;
        json << "{\n";
        json << "  \"tool\": \"bfa_cdn_downloader\",\n";
        json << "  \"manifest_kind\": \"installation\",\n";
        json << "  \"timestamp_utc\": \""
            << jsonEscape(timestampUtc) << "\",\n";
        json << "  \"install_root\": \""
            << jsonEscape(install.rootDirectory) << "\",\n";
        json << "  \"build_config\": \""
            << jsonEscape(result.buildConfigHash) << "\",\n";
        json << "  \"cdn_config\": \""
            << jsonEscape(result.cdnConfigHash) << "\",\n";
        json << "  \"state\": \"" << jsonEscape(install.state) << "\",\n";
        json << "  \"metadata_complete\": "
            << (install.metadataComplete ? "true" : "false") << ",\n";
        json << "  \"loose_indexes_complete\": "
            << (install.looseIndexesComplete ? "true" : "false")
            << ",\n";
        json << "  \"archive_indexes_complete\": "
            << (install.archiveIndexesComplete ? "true" : "false")
            << ",\n";
        json << "  \"data_archives_complete\": "
            << (install.dataArchivesComplete ? "true" : "false")
            << ",\n";
        json << "  \"patch_archives_complete\": "
            << (install.patchArchivesComplete ? "true" : "false")
            << ",\n";
        json << "  \"metadata_installed\": "
            << install.metadataInstalled << ",\n";
        json << "  \"loose_indexes_installed\": "
            << install.looseIndexesInstalled << ",\n";
        json << "  \"archive_indexes_installed\": "
            << install.archiveIndexesInstalled << ",\n";
        json << "  \"data_archives_installed\": "
            << install.dataArchivesInstalled << ",\n";
        json << "  \"patch_archives_installed\": "
            << install.patchArchivesInstalled << ",\n";
        json << "  \"imported_seed_files\": "
            << install.importedSeedFiles << ",\n";
        json << "  \"installed_bytes\": "
            << install.installedBytes << ",\n";
        json << "  \"files\": [\n";

        for (size_t i = 0; i < install.files.size(); ++i)
        {
            const InstallFileEntry& file = install.files[i];
            json << "    {\n";
            json << "      \"object_class\": \""
                << jsonEscape(file.objectClass) << "\",\n";
            json << "      \"logical_name\": \""
                << jsonEscape(file.logicalName) << "\",\n";
            json << "      \"source_relative\": \""
                << jsonEscape(file.sourceRelative) << "\",\n";
            json << "      \"install_relative\": \""
                << jsonEscape(file.installRelative) << "\",\n";
            json << "      \"status\": \""
                << jsonEscape(file.status) << "\",\n";
            json << "      \"verification\": \""
                << jsonEscape(file.verification) << "\",\n";
            json << "      \"bytes\": " << file.bytes << ",\n";
            json << "      \"detail\": \""
                << jsonEscape(file.detail) << "\"\n";
            json << "    }";
            if (i + 1 < install.files.size())
                json << ',';
            json << "\n";
        }

        json << "  ],\n";
        json << "  \"error\": \"" << jsonEscape(install.error)
            << "\"\n";
        json << "}\n";
        return json.str();
    }
}
