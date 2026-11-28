#pragma once

// Portable test helpers shared by the Linux and Windows test builds.
// Only filesystem scratch operations live here; assertions and test
// logic stay in the individual test files.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace bfa_client_builder
{
    namespace tests
    {
        inline bool readFileBytes(
            const std::string& path,
            std::vector<uint8_t>& data)
        {
            std::ifstream input(path.c_str(), std::ios::binary);

            if (!input)
                return false;

            data.assign(
                std::istreambuf_iterator<char>(input),
                std::istreambuf_iterator<char>());

            return input.good() || input.eof();
        }

        inline bool writeFileBytes(
            const std::string& path,
            const std::vector<uint8_t>& data)
        {
            std::ofstream output(path.c_str(), std::ios::binary);

            if (!output)
                return false;

            if (!data.empty())
            {
                output.write(
                    reinterpret_cast<const char*>(data.data()),
                    static_cast<std::streamsize>(data.size()));
            }

            return static_cast<bool>(output);
        }

#ifdef _WIN32
        inline std::wstring testToWide(const std::string& text)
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

        inline bool pathExists(const std::string& path)
        {
#ifdef _WIN32
            const std::wstring wide = testToWide(path);

            if (wide.empty())
                return false;

            return GetFileAttributesW(wide.c_str()) !=
                INVALID_FILE_ATTRIBUTES;
#else
            struct stat status;
            return stat(path.c_str(), &status) == 0;
#endif
        }

        inline bool removeFileIfExists(const std::string& path)
        {
#ifdef _WIN32
            const std::wstring wide = testToWide(path);

            if (wide.empty())
                return false;

            if (GetFileAttributesW(wide.c_str()) ==
                INVALID_FILE_ATTRIBUTES)
                return true;

            return DeleteFileW(wide.c_str()) != 0;
#else
            if (!pathExists(path))
                return true;

            return unlink(path.c_str()) == 0;
#endif
        }

        inline long long fileSizeBytes(const std::string& path)
        {
#ifdef _WIN32
            const std::wstring wide = testToWide(path);

            if (wide.empty())
                return -1;

            WIN32_FILE_ATTRIBUTE_DATA attributes;

            if (!GetFileAttributesExW(
                    wide.c_str(),
                    GetFileExInfoStandard,
                    &attributes))
                return -1;

            const long long high =
                static_cast<long long>(attributes.nFileSizeHigh);
            const long long low =
                static_cast<long long>(attributes.nFileSizeLow);

            return (high << 32) | low;
#else
            struct stat status;

            if (stat(path.c_str(), &status) != 0)
                return -1;

            return static_cast<long long>(status.st_size);
#endif
        }

#ifdef _WIN32
        inline unsigned int fileModeBits(const std::string& path)
        {
            // Windows has no POSIX mode bits; tests must guard
            // permission assertions with #ifndef _WIN32.
            (void)path;
            return 0;
        }
#else
        inline unsigned int fileModeBits(const std::string& path)
        {
            struct stat status;

            if (stat(path.c_str(), &status) != 0)
                return 0xFFFFFFFFu;

            return static_cast<unsigned int>(status.st_mode & 0777);
        }
#endif

        inline std::vector<std::string> listDirectory(
            const std::string& path)
        {
            std::vector<std::string> names;

#ifdef _WIN32
            const std::wstring wide = testToWide(path);

            if (wide.empty())
                return names;

            const std::wstring pattern = wide + L"\\*";
            WIN32_FIND_DATAW entry;
            const HANDLE search =
                FindFirstFileW(pattern.c_str(), &entry);

            if (search == INVALID_HANDLE_VALUE)
                return names;

            do
            {
                if (wcscmp(entry.cFileName, L".") == 0 ||
                    wcscmp(entry.cFileName, L"..") == 0)
                    continue;

                std::string name;
                const int required = WideCharToMultiByte(
                    CP_UTF8, 0, entry.cFileName, -1,
                    nullptr, 0, nullptr, nullptr);

                if (required > 0)
                {
                    std::string buffer(
                        static_cast<size_t>(required), '\0');
                    WideCharToMultiByte(
                        CP_UTF8, 0, entry.cFileName, -1,
                        &buffer[0], required, nullptr, nullptr);
                    buffer.resize(strlen(buffer.c_str()));
                    name = buffer;
                }

                names.push_back(name);
            }
            while (FindNextFileW(search, &entry));

            FindClose(search);
#else
            std::string command =
                "ls -1 -A '" + path + "' 2>/dev/null";
            FILE* pipe = popen(command.c_str(), "r");

            if (pipe == nullptr)
                return names;

            char line[4096];

            while (fgets(line, sizeof(line), pipe) != nullptr)
            {
                std::string name(line);

                while (!name.empty() &&
                    (name[name.size() - 1] == '\n' ||
                     name[name.size() - 1] == '\r'))
                    name.erase(name.size() - 1);

                if (!name.empty())
                    names.push_back(name);
            }

            pclose(pipe);
#endif

            return names;
        }

        // Creates a fresh empty temporary directory and returns its
        // path, or an empty string on failure.
        inline std::string makeTempDirectory(const std::string& prefix)
        {
#ifdef _WIN32
            wchar_t temporaryRoot[MAX_PATH + 1];

            if (GetTempPathW(MAX_PATH, temporaryRoot) == 0)
                return std::string();

            for (unsigned int attempt = 0; attempt < 100; ++attempt)
            {
                wchar_t candidate[MAX_PATH + 1];

                const unsigned int unique =
                    static_cast<unsigned int>(
                        GetCurrentProcessId()) ^
                    static_cast<unsigned int>(GetTickCount()) ^
                    attempt;

                _snwprintf(
                    candidate,
                    MAX_PATH,
                    L"%sbfa-%hs-%08x",
                    temporaryRoot,
                    prefix.c_str(),
                    unique);

                if (CreateDirectoryW(candidate, nullptr))
                {
                    std::string result;
                    const int required = WideCharToMultiByte(
                        CP_UTF8, 0, candidate, -1,
                        nullptr, 0, nullptr, nullptr);

                    if (required > 0)
                    {
                        std::string buffer(
                            static_cast<size_t>(required), '\0');
                        WideCharToMultiByte(
                            CP_UTF8, 0, candidate, -1,
                            &buffer[0], required, nullptr, nullptr);
                        buffer.resize(strlen(buffer.c_str()));
                        result = buffer;
                    }

                    return result;
                }
            }

            return std::string();
#else
            std::string templatePath =
                std::string("/tmp/") + prefix + ".XXXXXX";
            std::vector<char> buffer(
                templatePath.begin(), templatePath.end());
            buffer.push_back('\0');

            char* result = mkdtemp(buffer.data());

            if (result == nullptr)
                return std::string();

            return std::string(result);
#endif
        }

        // Removes every entry inside the directory, then the directory
        // itself. Test directories contain only plain files.
        inline bool removeDirectoryRecursive(const std::string& path)
        {
            const std::vector<std::string> entries =
                listDirectory(path);

            for (size_t i = 0; i < entries.size(); ++i)
            {
                if (!removeFileIfExists(path + "/" + entries[i]))
                    return false;
            }

#ifdef _WIN32
            const std::wstring wide = testToWide(path);

            if (wide.empty())
                return false;

            return RemoveDirectoryW(wide.c_str()) != 0;
#else
            return rmdir(path.c_str()) == 0;
#endif
        }
    }
}
