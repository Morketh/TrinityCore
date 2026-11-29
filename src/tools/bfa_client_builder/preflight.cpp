#include "preflight.hpp"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace bfa_client_builder
{
    namespace
    {
        struct HttpResult
        {
            bool transportOk;
            int status;
            std::string body;
            std::string headers;
            std::string error;

            HttpResult()
                : transportOk(false),
                  status(0)
            {
            }
        };

        void printCheck(
            const char* status,
            const std::string& name,
            const std::string& detail)
        {
            std::printf("  [%s] %s", status, name.c_str());

            if (!detail.empty())
                std::printf(" -- %s", detail.c_str());

            std::printf("\n");
            std::fflush(stdout);
        }

        bool resolveHost(
            const std::string& host,
            std::vector<std::string>& addresses,
            std::string& error)
        {
            addrinfo hints;
            std::memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;

            addrinfo* result = nullptr;
            const int rc = getaddrinfo(host.c_str(), nullptr, &hints, &result);

            if (rc != 0)
            {
                error = std::string("getaddrinfo: ") + gai_strerror(rc);
                return false;
            }

            for (addrinfo* item = result; item != nullptr;
                 item = item->ai_next)
            {
                char text[INET_ADDRSTRLEN];

                if (inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(
                        item->ai_addr)->sin_addr, text, sizeof(text)) ==
                    nullptr)
                    continue;

                addresses.push_back(text);
            }

            freeaddrinfo(result);

            if (addresses.empty())
            {
                error = "no IPv4 address returned";
                return false;
            }

            return true;
        }

        int connectWithTimeout(
            const std::string& address,
            uint16_t port,
            int timeoutSeconds,
            std::string& error)
        {
            const int fd = socket(AF_INET, SOCK_STREAM, 0);

            if (fd < 0)
            {
                error = std::string("socket: ") + std::strerror(errno);
                return -1;
            }

            timeval budget;
            budget.tv_sec = timeoutSeconds;
            budget.tv_usec = 0;
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &budget, sizeof(budget));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &budget, sizeof(budget));

            sockaddr_in target;
            std::memset(&target, 0, sizeof(target));
            target.sin_family = AF_INET;
            target.sin_port = htons(port);

            if (inet_pton(AF_INET, address.c_str(), &target.sin_addr) != 1)
            {
                error = "not an IPv4 address: " + address;
                close(fd);
                return -1;
            }

            if (connect(fd, reinterpret_cast<sockaddr*>(&target),
                    sizeof(target)) != 0)
            {
                error = std::strerror(errno);
                close(fd);
                return -1;
            }

            return fd;
        }

        bool sendAll(int fd, const std::string& data, std::string& error)
        {
            size_t sent = 0;

            while (sent < data.size())
            {
                const ssize_t rc = send(
                    fd, data.data() + sent, data.size() - sent, 0);

                if (rc <= 0)
                {
                    error = std::string("send: ") + std::strerror(errno);
                    return false;
                }

                sent += static_cast<size_t>(rc);
            }

            return true;
        }

        HttpResult httpGet(
            const std::string& host,
            uint16_t port,
            const std::string& path,
            const std::string& range,
            int timeoutSeconds)
        {
            HttpResult result;
            std::string addressError;
            std::vector<std::string> addresses;

            if (!resolveHost(host, addresses, addressError))
            {
                result.error = "resolve failed: " + addressError;
                return result;
            }

            std::string connectError;
            const int fd = connectWithTimeout(
                addresses.front(), port, timeoutSeconds, connectError);

            if (fd < 0)
            {
                result.error = "connect failed: " + connectError;
                return result;
            }

            std::ostringstream request;
            request << "GET " << path << " HTTP/1.1\r\n";
            request << "Host: " << host;
            if (port != 80)
                request << ":" << port;
            request << "\r\n";
            request << "Connection: close\r\n";
            request << "User-Agent: bfa_client_patcher/preflight\r\n";

            if (!range.empty())
                request << "Range: " << range << "\r\n";

            request << "\r\n";

            std::string sendError;

            if (!sendAll(fd, request.str(), sendError))
            {
                result.error = sendError;
                close(fd);
                return result;
            }

            std::string raw;
            char buffer[8192];

            while (true)
            {
                const ssize_t got = recv(fd, buffer, sizeof(buffer), 0);

                if (got == 0)
                    break;

                if (got < 0)
                {
                    if (raw.empty())
                    {
                        result.error = std::string("recv: ") +
                            std::strerror(errno);
                        close(fd);
                        return result;
                    }

                    break;
                }

                raw.append(buffer, static_cast<size_t>(got));

                if (raw.size() > 512 * 1024)
                    break;
            }

            close(fd);
            result.transportOk = true;

            const size_t headerEnd = raw.find("\r\n\r\n");

            if (headerEnd == std::string::npos)
            {
                result.error = "malformed HTTP response";
                result.transportOk = false;
                return result;
            }

            const std::string head = raw.substr(0, headerEnd);
            result.headers = head;
            result.body = raw.substr(headerEnd + 4);

            std::istringstream headStream(head);
            std::string statusLine;
            std::getline(headStream, statusLine);

            if (statusLine.compare(0, 5, "HTTP/") != 0)
            {
                result.error = "missing HTTP status line";
                result.transportOk = false;
                return result;
            }

            const size_t space = statusLine.find(' ');
            result.status = std::atoi(statusLine.c_str() + space + 1);
            return result;
        }

        std::vector<std::string> splitPipes(const std::string& line)
        {
            std::vector<std::string> out;
            std::string current;

            for (size_t i = 0; i < line.size(); ++i)
            {
                const char c = line[i];

                if (c == '\r')
                    continue;

                if (c == '|')
                {
                    out.push_back(current);
                    current.clear();
                    continue;
                }

                current.push_back(c);
            }

            out.push_back(current);
            return out;
        }

        std::string lowerAscii(const std::string& text)
        {
            std::string out = text;

            for (size_t i = 0; i < out.size(); ++i)
            {
                if (out[i] >= 'A' && out[i] <= 'Z')
                    out[i] = static_cast<char>(out[i] - 'A' + 'a');
            }

            return out;
        }

        // NGDP responses are pipe-delimited tables (header row, data row).
        // Older metadata uses key=value lines; both are accepted.
        std::string fieldValue(
            const std::string& body,
            const std::string& key)
        {
            std::vector<std::string> lines;
            std::istringstream stream(body);
            std::string line;

            while (std::getline(stream, line))
            {
                if (!line.empty() && line[line.size() - 1] == '\r')
                    line.erase(line.size() - 1);

                if (!line.empty())
                    lines.push_back(line);
            }

            if (lines.size() >= 2 && lines[0].find('|') != std::string::npos)
            {
                const std::vector<std::string> header = splitPipes(lines[0]);
                const std::vector<std::string> values = splitPipes(lines[1]);

                for (size_t i = 0; i < header.size() && i < values.size();
                     ++i)
                {
                    std::string name = lowerAscii(header[i]);
                    const size_t bang = name.find('!');

                    if (bang != std::string::npos)
                        name = name.substr(0, bang);

                    if (name == key)
                        return values[i];
                }

                return std::string();
            }

            for (size_t i = 0; i < lines.size(); ++i)
            {
                const std::string& current = lines[i];
                const size_t equals = current.find('=');

                if (equals == std::string::npos)
                    continue;

                if (lowerAscii(current.substr(0, equals)) != key)
                    continue;

                std::string value = current.substr(equals + 1);

                while (!value.empty() && (value[0] == ' ' || value[0] == '\t'))
                    value.erase(0, 1);

                return value;
            }

            return std::string();
        }

        bool isHexKey(const std::string& value, size_t length)
        {
            if (value.size() != length)
                return false;

            for (size_t i = 0; i < value.size(); ++i)
            {
                const char c = value[i];
                const bool digit = c >= '0' && c <= '9';
                const bool lower = c >= 'a' && c <= 'f';
                const bool upper = c >= 'A' && c <= 'F';

                if (!digit && !lower && !upper)
                    return false;
            }

            return true;
        }

        bool fail(
            PreflightResult& result,
            const char* stage,
            const std::string& message)
        {
            result.passed = false;
            result.failureStage = stage;
            std::printf("\nPREFLIGHT FAILED\n");
            std::printf("  %s\n", message.c_str());
            std::printf("  No output executable was created.\n");
            std::printf("  Failure stage: %s\n", stage);
            std::fflush(stdout);
            return false;
        }
    }

    bool parseEndpoint(
        const std::string& text,
        uint16_t defaultPort,
        PreflightEndpoint& out)
    {
        if (text.empty())
            return false;

        std::string host = text;
        uint16_t port = defaultPort;
        const size_t colon = text.rfind(':');

        if (colon != std::string::npos && text.find(':') == colon)
        {
            host = text.substr(0, colon);
            const std::string portText = text.substr(colon + 1);

            if (portText.empty())
                return false;

            char* end = nullptr;
            const long value = std::strtol(portText.c_str(), &end, 10);

            if (end == nullptr || *end != '\0' || value < 1 || value > 65535)
                return false;

            port = static_cast<uint16_t>(value);
        }

        if (host.empty())
            return false;

        out.host = host;
        out.port = port;
        return true;
    }


        struct ArchiveRef
        {
            std::string ekey;
            uint64_t firstOffset;
            uint64_t firstSize;
            uint64_t totalSize;

            ArchiveRef()
                : firstOffset(0), firstSize(0), totalSize(0)
            {
            }
        };

        uint32_t readU32Be(const uint8_t* p)
        {
            return (static_cast<uint32_t>(p[0]) << 24) |
                (static_cast<uint32_t>(p[1]) << 16) |
                (static_cast<uint32_t>(p[2]) << 8) |
                static_cast<uint32_t>(p[3]);
        }

        uint32_t readU32Le(const uint8_t* p)
        {
            return static_cast<uint32_t>(p[0]) |
                (static_cast<uint32_t>(p[1]) << 8) |
                (static_cast<uint32_t>(p[2]) << 16) |
                (static_cast<uint32_t>(p[3]) << 24);
        }

        // Structural validation of an NGDP archive index: 28-byte footer,
        // blocked layout, non-empty entry table. Mirrors the rules the
        // downloader's parser enforces, without copying its full code.
        bool parseArchiveIndex(
            const std::string& body,
            ArchiveRef& out,
            std::string& error)
        {
            if (body.size() < 28 + 8)
            {
                error = "index is shorter than its footer";
                return false;
            }

            const std::vector<char> bytes(body.begin(), body.end());
            const unsigned char* footer =
                reinterpret_cast<const unsigned char*>(body.data()) +
                body.size() - 28;
            const uint8_t blockKb = footer[11];
            const uint8_t offsetBytes = footer[12];
            const uint8_t sizeBytes = footer[13];
            const uint8_t keyBytes = footer[14];
            const uint8_t hashBytes = footer[15];
            const uint32_t count = readU32Le(footer + 16);
            (void)bytes;

            if (blockKb == 0 || keyBytes == 0 || sizeBytes == 0 ||
                offsetBytes == 0 || hashBytes == 0)
            {
                error = "index footer fields are invalid";
                return false;
            }

            if (count == 0)
            {
                error = "index advertises no entries";
                return false;
            }

            const size_t entrySize =
                static_cast<size_t>(keyBytes) + sizeBytes + offsetBytes;
            const size_t blockSize =
                static_cast<size_t>(blockKb) << 10;
            const size_t stride =
                blockSize + keyBytes + hashBytes;

            if (entrySize == 0 || stride == 0 ||
                (body.size() - 28) % stride != 0)
            {
                error = "index body does not match its block layout";
                return false;
            }

            if (static_cast<size_t>(count) >
                (body.size() - 28) / stride * (blockSize / entrySize))
            {
                error = "index entry count exceeds block capacity";
                return false;
            }

            const unsigned char* entry =
                reinterpret_cast<const unsigned char*>(body.data());
            const uint32_t rawSize = readU32Be(entry + keyBytes);
            const uint32_t rawOffset =
                readU32Be(entry + keyBytes + sizeBytes);

            if (rawSize == 0)
            {
                error = "first index entry has no payload";
                return false;
            }

            out.ekey.assign(reinterpret_cast<const char*>(entry), keyBytes);
            out.firstSize = rawSize;
            out.firstOffset = rawOffset;
            out.totalSize = rawOffset + rawSize;
            return true;
        }

    bool runPreflight(
        const PreflightOptions& options,
        PreflightResult& result)
    {
        result = PreflightResult();

        std::printf("\nAUTHENTICATION SERVER\n");

        std::vector<std::string> authAddresses;
        std::string resolveError;

        if (!resolveHost(options.authHost, authAddresses, resolveError))
        {
            printCheck("FAIL", "Host resolution: " + options.authHost,
                resolveError);
            return fail(result, "Authentication server resolution",
                options.authHost + " could not be resolved: " + resolveError);
        }

        printCheck("PASS", "Host resolution: " + options.authHost,
            authAddresses.front());

        std::string connectError;
        const int authFd = connectWithTimeout(
            authAddresses.front(), options.authPort,
            options.timeoutSeconds, connectError);

        if (authFd < 0)
        {
            printCheck("FAIL", "TCP " + std::to_string(options.authPort) +
                " reachable", connectError);
            return fail(result, "Authentication server connectivity",
                "TCP connection to " + authAddresses.front() + ":" +
                std::to_string(options.authPort) + " failed: " +
                connectError);
        }

        close(authFd);
        printCheck("PASS", "TCP " + std::to_string(options.authPort) +
            " reachable", authAddresses.front());
        printCheck("SKIP",
            "Authentication protocol handshake",
            "TrinityCore only answers after a logon challenge; a probe "
            "would need an account and is not attempted");

        // Login REST is optional unless the operator demands it.
        const HttpResult rest = httpGet(
            options.authHost, options.restPort, "/", std::string(),
            options.timeoutSeconds);

        const char* restStatus = "SKIP";

        if (!rest.transportOk)
        {
            const std::string detail = "unreachable: " + rest.error;

            if (options.requireRest)
            {
                printCheck("FAIL", "Login REST " +
                    std::to_string(options.restPort), detail);
                return fail(result, "Authentication REST service",
                    detail);
            }

            printCheck("SKIP", "Login REST " +
                std::to_string(options.restPort), detail + " (optional)");
        }
        else if (rest.status >= 200 && rest.status < 500)
        {
            restStatus = "PASS";
            printCheck(restStatus, "Login REST " +
                std::to_string(options.restPort),
                "HTTP " + std::to_string(rest.status));
        }
        else if (options.requireRest)
        {
            printCheck("FAIL", "Login REST " +
                std::to_string(options.restPort),
                "HTTP " + std::to_string(rest.status));
            return fail(result, "Authentication REST service",
                "unexpected HTTP status " + std::to_string(rest.status));
        }
        else
        {
            printCheck("SKIP", "Login REST " +
                std::to_string(options.restPort),
                "HTTP " + std::to_string(rest.status) + " (optional)");
        }

        std::printf("\nCDN DISCOVERY (%s:%u)\n", options.cdnHost.c_str(),
            static_cast<unsigned>(options.cdnPort));

        std::vector<std::string> cdnAddresses;
        std::string cdnResolveError;

        if (!resolveHost(options.cdnHost, cdnAddresses, cdnResolveError))
        {
            printCheck("FAIL", "Host resolution: " + options.cdnHost,
                cdnResolveError);
            return fail(result, "CDN host resolution",
                options.cdnHost + ": " + cdnResolveError);
        }

        printCheck("PASS", "Host resolution: " + options.cdnHost,
            cdnAddresses.front());

        std::string cdnConnectError;
        const int cdnFd = connectWithTimeout(
            cdnAddresses.front(), options.cdnPort,
            options.timeoutSeconds, cdnConnectError);

        if (cdnFd < 0)
        {
            printCheck("FAIL", "CDN endpoint reachable", cdnConnectError);
            return fail(result, "CDN connectivity",
                "TCP connection to " + cdnAddresses.front() + ":" +
                std::to_string(options.cdnPort) + " failed: " +
                cdnConnectError);
        }

        close(cdnFd);
        printCheck("PASS", "CDN endpoint reachable", cdnAddresses.front());

        const HttpResult versions = httpGet(
            options.cdnHost, options.cdnPort, "/versions/35662",
            std::string(), options.timeoutSeconds);

        if (!versions.transportOk || versions.status != 200)
        {
            const std::string detail = versions.transportOk
                ? "HTTP " + std::to_string(versions.status)
                : versions.error;
            printCheck("FAIL", "GET /versions/35662", detail);
            return fail(result, "CDN discovery /versions",
                "GET /versions/35662 failed: " + detail);
        }

        printCheck("PASS", "GET /versions/35662",
            "HTTP 200, " + std::to_string(versions.body.size()) + " bytes");

        const std::string buildConfig =
            fieldValue(versions.body, "buildconfig");

        if (!isHexKey(buildConfig, 32))
        {
            printCheck("FAIL", "Build 35662 found",
                "versions response has no buildconfig key");
            return fail(result, "CDN discovery /versions",
                "the versions response does not describe build 35662");
        }

        printCheck("PASS", "Build 35662 found", "buildconfig " + buildConfig);

        const HttpResult cdns = httpGet(
            options.cdnHost, options.cdnPort, "/cdns/35662",
            std::string(), options.timeoutSeconds);

        if (!cdns.transportOk || cdns.status != 200)
        {
            const std::string detail = cdns.transportOk
                ? "HTTP " + std::to_string(cdns.status)
                : cdns.error;
            printCheck("FAIL", "GET /cdns/35662", detail);
            return fail(result, "CDN discovery /cdns",
                "GET /cdns/35662 failed: " + detail);
        }

        const std::string hosts = fieldValue(cdns.body, "hosts");

        if (hosts.empty())
        {
            printCheck("FAIL", "CDN configuration parsed",
                "cdns response advertises no hosts");
            return fail(result, "CDN discovery /cdns",
                "the cdns response advertises no CDN hosts");
        }

        printCheck("PASS", "GET /cdns/35662", "HTTP 200, hosts: " + hosts);
        printCheck("PASS", "CDN configuration parsed", cdns.body.size() ?
            "hosts advertised" : "empty body");

        std::printf("\nCDN ASSET ROUTES\n");

        const std::string metadataPath = "/tpr/configs/data/" +
            buildConfig.substr(0, 2) + "/" + buildConfig.substr(2, 2) +
            "/" + buildConfig;
        const HttpResult metadata = httpGet(
            options.cdnHost, options.cdnPort, metadataPath,
            std::string(), options.timeoutSeconds);

        if (!metadata.transportOk || metadata.status != 200 ||
            metadata.body.empty())
        {
            const std::string detail = metadata.transportOk
                ? "HTTP " + std::to_string(metadata.status)
                : metadata.error;
            printCheck("FAIL", "Metadata route", detail);
            return fail(result, "CDN asset route (metadata)",
                "GET " + metadataPath + " failed: " + detail);
        }

        printCheck("PASS", "Metadata route",
            "HTTP 200, " + std::to_string(metadata.body.size()) + " bytes");

        std::printf("\nCDN ASSET VALIDATION\n");

        const std::string cdnConfigHash =
            fieldValue(versions.body, "cdnconfig");

        if (!isHexKey(cdnConfigHash, 32))
        {
            printCheck("FAIL", "CDN configuration resolved",
                "versions response has no cdnconfig key");
            return fail(result, "CDN asset validation",
                "the versions response does not advertise a CDN config");
        }

        const std::string cdnConfigPath = "/tpr/configs/cdn/" +
            cdnConfigHash.substr(0, 2) + "/" +
            cdnConfigHash.substr(2, 2) + "/" + cdnConfigHash;
        const HttpResult cdnConfig = httpGet(
            options.cdnHost, options.cdnPort, cdnConfigPath,
            std::string(), options.timeoutSeconds);

        if (!cdnConfig.transportOk || cdnConfig.status != 200)
        {
            const std::string detail = cdnConfig.transportOk
                ? "HTTP " + std::to_string(cdnConfig.status)
                : cdnConfig.error;
            printCheck("FAIL", "CDN configuration object", detail);
            return fail(result, "CDN asset validation",
                "GET " + cdnConfigPath + " failed: " + detail);
        }

        std::string archiveKey;

        {
            std::istringstream stream(cdnConfig.body);
            std::string line;

            while (std::getline(stream, line))
            {
                if (!line.empty() && line[line.size() - 1] == '\r')
                    line.erase(line.size() - 1);

                const size_t equals = line.find('=');

                if (equals == std::string::npos)
                    continue;

                std::string name = lowerAscii(
                    line.substr(0, equals));

                while (!name.empty() &&
                       (name[name.size() - 1] == ' ' ||
                        name[name.size() - 1] == '\t'))
                    name.erase(name.size() - 1);
                const size_t start = line.find_first_not_of(
                    " \t", equals + 1);

                if (name != "archives" || start == std::string::npos)
                    continue;

                const size_t end = line.find_first_of(" \t", start);

                if (end == std::string::npos)
                    archiveKey = line.substr(start);
                else
                    archiveKey = line.substr(start, end - start);
                break;
            }
        }

        if (!isHexKey(archiveKey, 32))
        {
            printCheck("FAIL", "Archive index selected",
                "CDN config lists no usable archive EKey (" +
                cdnConfigPath + ", " +
                std::to_string(cdnConfig.body.size()) + " bytes)");
            return fail(result, "CDN asset validation",
                "the CDN configuration advertises no data archives");
        }

        printCheck("PASS", "Archive index selected", archiveKey);

        const std::string indexPath = "/tpr/wow/data/" + archiveKey +
            ".index";
        const HttpResult index = httpGet(
            options.cdnHost, options.cdnPort, indexPath,
            std::string(), options.timeoutSeconds);

        if (!index.transportOk || index.status != 200)
        {
            const std::string detail = index.transportOk
                ? "HTTP " + std::to_string(index.status)
                : index.error;
            printCheck("FAIL", "Archive index downloaded", detail);
            return fail(result, "CDN asset validation",
                "GET " + indexPath + " failed: " + detail);
        }

        printCheck("PASS", "Archive index downloaded",
            "HTTP 200, " + std::to_string(index.body.size()) + " bytes");

        ArchiveRef archive;
        std::string indexError;

        if (!parseArchiveIndex(index.body, archive, indexError))
        {
            printCheck("FAIL", "Archive index structurally validated",
                indexError);
            return fail(result, "CDN asset validation",
                "archive index " + archiveKey + " failed validation: " +
                indexError);
        }

        printCheck("PASS", "Archive index structurally validated",
            "first entry offset " + std::to_string(archive.firstOffset) +
            ", size " + std::to_string(archive.firstSize));

        const std::string payloadPath = "/tpr/wow/data/" +
            archiveKey.substr(0, 2) + "/" + archiveKey.substr(2, 2) +
            "/" + archiveKey;
        const uint64_t rangeEnd = 3;
        const HttpResult rangeResult = httpGet(
            options.cdnHost, options.cdnPort, payloadPath,
            "bytes=0-" + std::to_string(rangeEnd),
            options.timeoutSeconds);

        if (!rangeResult.transportOk)
        {
            printCheck("FAIL", "Archive payload range request",
                rangeResult.error);
            return fail(result, "CDN asset validation",
                "GET " + payloadPath + " failed: " + rangeResult.error);
        }

        if (rangeResult.status != 206)
        {
            printCheck("FAIL", "Archive payload range request",
                "HTTP " + std::to_string(rangeResult.status) +
                " (expected 206)");
            return fail(result, "CDN asset validation",
                "range request returned HTTP " +
                std::to_string(rangeResult.status) + ", expected 206");
        }

        printCheck("PASS", "Archive payload range request", "HTTP 206");

        std::string contentRange;
        {
            std::istringstream stream(rangeResult.headers);
            std::string line;

            while (std::getline(stream, line))
            {
                if (!line.empty() && line[line.size() - 1] == '\r')
                    line.erase(line.size() - 1);

                if (lowerAscii(line).compare(0, 14, "content-range:") == 0)
                {
                    contentRange = line.substr(14);
                    break;
                }
            }
        }

        if (contentRange.empty())
        {
            printCheck("FAIL", "Content-Range validated",
                "response has no Content-Range header");
            return fail(result, "CDN asset validation",
                "range response omitted Content-Range");
        }

        uint64_t start = 0;
        uint64_t end = 0;

        if (std::sscanf(contentRange.c_str(), " bytes %llu-%llu",
                reinterpret_cast<unsigned long long*>(&start),
                reinterpret_cast<unsigned long long*>(&end)) != 2 &&
            std::sscanf(contentRange.c_str(), "bytes %llu-%llu",
                reinterpret_cast<unsigned long long*>(&start),
                reinterpret_cast<unsigned long long*>(&end)) != 2)
        {
            printCheck("FAIL", "Content-Range validated",
                "unparseable Content-Range: " + contentRange);
            return fail(result, "CDN asset validation",
                "malformed Content-Range: " + contentRange);
        }

        if (start != 0 || end != rangeEnd ||
            rangeResult.body.size() != rangeEnd + 1)
        {
            printCheck("FAIL", "Content-Range validated",
                "start " + std::to_string(start) + ", end " +
                std::to_string(end) + ", bytes " +
                std::to_string(rangeResult.body.size()));
            return fail(result, "CDN asset validation",
                "Content-Range or body length does not match the request");
        }

        printCheck("PASS", "HTTP 206 and Content-Range validated",
            contentRange);

        std::printf("\nPREFLIGHT RESULT\n");
        printCheck("PASS", "All mandatory checks passed", "");

        result.passed = true;
        return true;
    }
}
