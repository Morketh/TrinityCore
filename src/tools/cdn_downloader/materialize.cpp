#include "materialize.hpp"

#include <cstdio>
#include <fstream>

#ifdef _WIN32
#include <direct.h>
#define TWW_MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#define TWW_MKDIR(path) mkdir(path, 0755)
#endif

namespace cdn_downloader
{
    namespace
    {
        bool readWholeFile(
            const std::string& path,
            std::vector<uint8_t>& out)
        {
            std::ifstream stream(path.c_str(), std::ios::binary);

            if (!stream.is_open())
                return false;

            out.assign(
                (std::istreambuf_iterator<char>(stream)),
                std::istreambuf_iterator<char>());
            return true;
        }

        bool makeParents(const std::string& path)
        {
            const size_t slash = path.find_last_of('/');

            if (slash == std::string::npos)
                return true;

            const std::string directory = path.substr(0, slash);

            for (size_t i = 1; i <= directory.size(); ++i)
            {
                if (i != directory.size() && directory[i] != '/')
                    continue;

                const std::string partial = directory.substr(0, i);

                if (partial.empty())
                    continue;

                if (TWW_MKDIR(partial.c_str()) != 0)
                {
                    std::ifstream probe(partial.c_str());
                    if (!probe.is_open())
                        return false;
                }
            }

            return true;
        }

        bool writeAtomically(
            const std::string& path,
            const std::vector<uint8_t>& bytes,
            std::string& errorOut)
        {
            const std::string temporary = path + ".part";

            {
                std::ofstream stream(
                    temporary.c_str(),
                    std::ios::binary | std::ios::trunc);

                if (!stream.is_open())
                {
                    errorOut = "cannot open temporary file: " + temporary;
                    return false;
                }

                stream.write(
                    reinterpret_cast<const char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));

                if (!stream.good())
                {
                    stream.close();
                    std::remove(temporary.c_str());
                    errorOut = "failed writing temporary file";
                    return false;
                }
            }

            if (std::rename(temporary.c_str(), path.c_str()) != 0)
            {
                std::remove(temporary.c_str());
                errorOut = "failed to rename into place: " + path;
                return false;
            }

            return true;
        }

        std::string joinOutput(
            const std::string& directory,
            const std::string& relative)
        {
            if (directory.empty())
                return relative;

            const char last = directory[directory.size() - 1];

            if (last == '/' || last == '\\')
                return directory + relative;

            return directory + "/" + relative;
        }
    }

    bool validateRelativePath(
        const std::string& relativePath,
        std::string& errorOut)
    {
        errorOut.clear();

        if (relativePath.empty())
        {
            errorOut = "path is empty";
            return false;
        }

        if (relativePath[0] == '/' || relativePath[0] == '\\')
        {
            errorOut = "absolute paths are rejected";
            return false;
        }

        if (relativePath.find('\\') != std::string::npos)
        {
            errorOut = "backslashes are rejected; use '/' separators";
            return false;
        }

        if (relativePath.size() > 1 && relativePath[1] == ':')
        {
            errorOut = "drive-letter paths are rejected";
            return false;
        }

        size_t start = 0;

        while (start <= relativePath.size())
        {
            size_t end = relativePath.find('/', start);

            if (end == std::string::npos)
                end = relativePath.size();

            const std::string component =
                relativePath.substr(start, end - start);

            if (component.empty())
            {
                errorOut = "path has an empty component";
                return false;
            }

            if (component == "." || component == "..")
            {
                errorOut = "path traversal components are rejected";
                return false;
            }

            if (end == relativePath.size())
                break;

            start = end + 1;
        }

        return true;
    }

    std::string indexInstallPath(const std::string& hashHex)
    {
        if (hashHex.size() != 32)
            return std::string();

        return "Data/indices/" + hashHex + ".index";
    }

    std::string configInstallPath(const std::string& hashHex)
    {
        if (hashHex.size() != 32)
            return std::string();

        return "Data/config/" + hashHex.substr(0, 2) + "/" +
            hashHex.substr(2, 2) + "/" + hashHex;
    }

    MaterializeReport materialize(
        const std::vector<MaterializeItem>& items,
        const std::string& outputDirectory,
        bool dryRun)
    {
        MaterializeReport report;

        for (size_t i = 0; i < items.size(); ++i)
        {
            const MaterializeItem& item = items[i];

            MaterializeEntry entry;
            entry.name = item.logicalName;
            entry.relativePath = item.relativePath;

            if (item.relativePath.empty())
            {
                entry.detail =
                    "no verified mapping; installation path unknown";
                ++report.unresolved;
                report.entries.push_back(entry);
                continue;
            }

            std::string error;

            if (!validateRelativePath(item.relativePath, error))
            {
                entry.detail = "unsafe destination: " + error;
                ++report.failed;
                report.entries.push_back(entry);
                continue;
            }

            std::vector<uint8_t> source;

            if (!readWholeFile(item.sourcePath, source))
            {
                entry.detail = "source object is missing: " + item.sourcePath;
                ++report.failed;
                report.entries.push_back(entry);
                continue;
            }

            if (source.empty())
            {
                entry.detail = "source object is empty";
                ++report.failed;
                report.entries.push_back(entry);
                continue;
            }

            const std::string destination =
                joinOutput(outputDirectory, item.relativePath);

            std::vector<uint8_t> existing;

            if (readWholeFile(destination, existing) && existing == source)
            {
                entry.written = false;
                entry.detail = "destination already matches";
                entry.bytes = source.size();
                ++report.skipped;
                report.entries.push_back(entry);
                continue;
            }

            if (dryRun)
            {
                entry.written = false;
                entry.detail = "dry run: would write " + destination;
                entry.bytes = source.size();
                ++report.written;
                report.entries.push_back(entry);
                continue;
            }

            if (!makeParents(destination))
            {
                entry.detail = "cannot create destination directory";
                ++report.failed;
                report.entries.push_back(entry);
                continue;
            }

            if (!writeAtomically(destination, source, error))
            {
                entry.detail = error;
                ++report.failed;
                report.entries.push_back(entry);
                continue;
            }

            entry.written = true;
            entry.detail = "written to " + destination;
            entry.bytes = source.size();
            ++report.written;
            report.entries.push_back(entry);
        }

        if (report.failed > 0)
        {
            report.state = SourceCompleteness::Invalid;
            report.summary =
                "materialization failed for one or more items";
            return report;
        }

        if (report.unresolved > 0)
        {
            char detail[200];
            std::snprintf(
                detail, sizeof(detail),
                "%zu item(s) could not be mapped without the missing "
                "manifests; nothing was invented for them",
                report.unresolved);
            report.summary = detail;
            report.state = SourceCompleteness::Partial;
            return report;
        }

        report.state = SourceCompleteness::Complete;
        report.summary = "every mapped item is in place";
        return report;
    }
}
