#include "file_backend.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace bfa_cdn_downloader
{
    namespace
    {
#ifdef _WIN32
        std::wstring toWide(const std::string& text)
        {
            if (text.empty())
                return std::wstring();

            const int required = MultiByteToWideChar(
                CP_UTF8, 0, text.c_str(),
                static_cast<int>(text.size()), nullptr, 0);

            if (required <= 0)
                return std::wstring();

            std::wstring wide(static_cast<size_t>(required), L'\0');

            MultiByteToWideChar(
                CP_UTF8, 0, text.c_str(),
                static_cast<int>(text.size()), &wide[0], required);

            return wide;
        }
#endif
    }

    bool pathExists(const std::string& path)
    {
#ifdef _WIN32
        const std::wstring wide = toWide(path);

        if (wide.empty())
            return false;

        return GetFileAttributesW(wide.c_str()) !=
            INVALID_FILE_ATTRIBUTES;
#else
        struct stat status;
        return stat(path.c_str(), &status) == 0;
#endif
    }

    long long fileSize(const std::string& path)
    {
#ifdef _WIN32
        const std::wstring wide = toWide(path);

        if (wide.empty())
            return -1;

        WIN32_FILE_ATTRIBUTE_DATA attributes;

        if (!GetFileAttributesExW(
                wide.c_str(), GetFileExInfoStandard, &attributes))
            return -1;

        if (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            return -1;

        const unsigned long long high = attributes.nFileSizeHigh;
        const unsigned long long low = attributes.nFileSizeLow;

        return static_cast<long long>((high << 32) | low);
#else
        struct stat status;

        if (stat(path.c_str(), &status) != 0)
            return -1;

        if (S_ISDIR(status.st_mode))
            return -1;

        return static_cast<long long>(status.st_size);
#endif
    }

    bool makeDirectoriesRecursive(
        const std::string& path,
        std::string& errorOut)
    {
        if (path.empty())
        {
            errorOut = "empty directory path";
            return false;
        }

        std::string partial;

        for (size_t i = 0; i < path.size(); ++i)
        {
            const char character = path[i];
            partial.push_back(character);

            const bool separator =
                character == '/' || character == '\\';
            const bool last = (i + 1 == path.size());

            if (!separator && !last)
                continue;

            std::string component = partial;

            if (separator && !component.empty())
                component.erase(component.size() - 1);

            if (component.empty() || component == "/" ||
                component == ".")
                continue;

#ifdef _WIN32
            // Preserve drive-letter roots such as C:.
            const std::wstring wide = toWide(component);

            if (wide.empty())
            {
                errorOut = "invalid directory component";
                return false;
            }

            const DWORD attributes = GetFileAttributesW(wide.c_str());

            if (attributes != INVALID_FILE_ATTRIBUTES)
            {
                if (attributes & FILE_ATTRIBUTE_DIRECTORY)
                    continue;

                errorOut = "path component is not a directory";
                return false;
            }

            if (!CreateDirectoryW(wide.c_str(), nullptr))
            {
                errorOut = "could not create directory: " + component;
                return false;
            }
#else
            struct stat status;

            if (stat(component.c_str(), &status) == 0)
            {
                if (S_ISDIR(status.st_mode))
                    continue;

                errorOut = "path component is not a directory";
                return false;
            }

            if (mkdir(component.c_str(), 0755) != 0)
            {
                errorOut = "could not create directory: " + component;
                return false;
            }
#endif
        }

        return true;
    }

    bool readFileWhole(
        const std::string& path,
        std::vector<uint8_t>& dataOut,
        std::string& errorOut)
    {
        dataOut.clear();

        std::ifstream input(path.c_str(), std::ios::binary);

        if (!input)
        {
            errorOut = "could not open file: " + path;
            return false;
        }

        std::istreambuf_iterator<char> endIterator;
        dataOut.assign(
            std::istreambuf_iterator<char>(input), endIterator);

        if (input.bad())
        {
            errorOut = "read error: " + path;
            dataOut.clear();
            return false;
        }

        return true;
    }

    bool writeFileWhole(
        const std::string& path,
        const std::vector<uint8_t>& data,
        std::string& errorOut)
    {
        std::ofstream output(path.c_str(), std::ios::binary);

        if (!output)
        {
            errorOut = "could not open file for writing: " + path;
            return false;
        }

        if (!data.empty())
        {
            output.write(
                reinterpret_cast<const char*>(data.data()),
                static_cast<std::streamsize>(data.size()));
        }

        output.flush();

        if (!output)
        {
            errorOut = "write error: " + path;
            return false;
        }

        return true;
    }

    bool removeFileIfExists(
        const std::string& path,
        std::string& errorOut)
    {
        if (!pathExists(path))
            return true;

#ifdef _WIN32
        const std::wstring wide = toWide(path);

        if (wide.empty() || !DeleteFileW(wide.c_str()))
        {
            errorOut = "could not remove file: " + path;
            return false;
        }
#else
        if (unlink(path.c_str()) != 0)
        {
            errorOut = "could not remove file: " + path;
            return false;
        }
#endif

        return true;
    }

    bool renameReplace(
        const std::string& from,
        const std::string& to,
        std::string& errorOut)
    {
#ifdef _WIN32
        const std::wstring wideFrom = toWide(from);
        const std::wstring wideTo = toWide(to);

        if (wideFrom.empty() || wideTo.empty())
        {
            errorOut = "invalid path for rename";
            return false;
        }

        if (!MoveFileExW(
                wideFrom.c_str(),
                wideTo.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
        {
            errorOut = "could not rename output into place";
            return false;
        }

        return true;
#else
        if (rename(from.c_str(), to.c_str()) != 0)
        {
            errorOut = "could not rename output into place";
            return false;
        }

        return true;
#endif
    }

    std::string temporaryPathFor(const std::string& path)
    {
#ifdef _WIN32
        const unsigned long processId = GetCurrentProcessId();
#else
        const long processId = static_cast<long>(getpid());
#endif

        char suffix[64];
        std::snprintf(
            suffix, sizeof(suffix), ".part-%ld", processId);

        return path + suffix;
    }

    bool makeParentDirectories(
        const std::string& filePath,
        std::string& errorOut)
    {
        size_t separator = filePath.size();

        while (separator > 0)
        {
            const char character = filePath[separator - 1];

            if (character == '/' || character == '\\')
                break;

            --separator;
        }

        if (separator == 0)
            return true;

        const std::string parent =
            filePath.substr(0, separator);

        if (parent.empty() || parent == "/" || parent == ".")
            return true;

        return makeDirectoriesRecursive(parent, errorOut);
    }

    std::string joinPath(
        const std::string& base,
        const std::string& leaf)
    {
        if (base.empty())
            return leaf;

        const char last = base[base.size() - 1];

        if (last == '/' || last == '\\')
            return base + leaf;

        return base + "/" + leaf;
    }
}
