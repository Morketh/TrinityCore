#include "http_client.hpp"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <openssl/err.h>
#include <openssl/ssl.h>

namespace cdn_downloader
{
    namespace
    {
#ifdef _WIN32
        typedef SOCKET SocketType;
        const SocketType InvalidSocket = INVALID_SOCKET;

        struct WsaStartupGuard
        {
            WsaStartupGuard()
            {
                WSADATA data;
                WSAStartup(MAKEWORD(2, 2), &data);
            }
        };

        void ensureWsaStartup()
        {
            static WsaStartupGuard guard;
            (void)guard;
        }

        void closeSocket(SocketType socket)
        {
            closesocket(socket);
        }
#else
        typedef int SocketType;
        const SocketType InvalidSocket = -1;

        void ensureWsaStartup()
        {
        }

        void closeSocket(SocketType socket)
        {
            close(socket);
        }
#endif

        struct SslLibraryGuard
        {
            SslLibraryGuard()
            {
#if OPENSSL_VERSION_NUMBER < 0x10100000L
                SSL_library_init();
                SSL_load_error_strings();
#endif
            }
        };

        void ensureSslInitialized()
        {
            static SslLibraryGuard guard;
            (void)guard;
        }

        std::string sslLastError()
        {
            unsigned long code = ERR_get_error();

            if (code == 0)
                return "unknown TLS error";

            char buffer[256];
            ERR_error_string_n(code, buffer, sizeof(buffer));
            return std::string(buffer);
        }

        std::string toLowerCopy(const std::string& text)
        {
            std::string result = text;

            for (size_t i = 0; i < result.size(); ++i)
                result[i] = static_cast<char>(
                    std::tolower(static_cast<unsigned char>(result[i])));

            return result;
        }

        std::string trimCopy(const std::string& text)
        {
            size_t start = 0;
            size_t end = text.size();

            while (start < end && std::isspace(
                static_cast<unsigned char>(text[start])))
                ++start;

            while (end > start && std::isspace(
                static_cast<unsigned char>(text[end - 1])))
                --end;

            return text.substr(start, end - start);
        }

        // Abstraction over plain and TLS sockets.
        class Connection
        {
        public:
            Connection()
                : socket(InvalidSocket),
                  ssl(nullptr),
                  timedOut(false)
            {
            }

            ~Connection()
            {
                disconnect();
            }

            bool connectTo(
                const ParsedUrl& url,
                int timeoutSeconds,
                bool allowInsecureTls,
                bool& certificateVerified,
                std::string& errorOut);

            bool sendAll(const std::string& data, std::string& errorOut);

            // Returns bytes read (>0), 0 on EOF, -1 on error.
            int receive(uint8_t* buffer, size_t length);

            void disconnect();

            bool wasTimedOut() const
            {
                return timedOut;
            }

        private:
            Connection(const Connection&);
            Connection& operator=(const Connection&);

            SocketType socket;
            SSL* ssl;
            bool timedOut;
        };

        bool Connection::connectTo(
            const ParsedUrl& url,
            int timeoutSeconds,
            bool allowInsecureTls,
            bool& certificateVerified,
            std::string& errorOut)
        {
            ensureWsaStartup();
            ensureSslInitialized();

            certificateVerified = false;

            char portText[16];
            std::snprintf(
                portText, sizeof(portText), "%d", url.port);

            struct addrinfo hints;
            std::memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;

            struct addrinfo* resolved = nullptr;
            const int resolveResult = getaddrinfo(
                url.host.c_str(), portText, &hints, &resolved);

            if (resolveResult != 0 || resolved == nullptr)
            {
                errorOut = "DNS resolution failed for host: " + url.host;
                return false;
            }

            bool connected = false;

            for (struct addrinfo* info = resolved; info != nullptr;
                info = info->ai_next)
            {
                socket = ::socket(
                    info->ai_family,
                    info->ai_socktype,
                    info->ai_protocol);

                if (socket == InvalidSocket)
                    continue;

#ifdef SO_RCVTIMEO
                {
#ifdef _WIN32
                    DWORD milliseconds =
                        static_cast<DWORD>(timeoutSeconds) * 1000u;
                    setsockopt(
                        socket, SOL_SOCKET, SO_RCVTIMEO,
                        reinterpret_cast<const char*>(&milliseconds),
                        sizeof(milliseconds));
                    setsockopt(
                        socket, SOL_SOCKET, SO_SNDTIMEO,
                        reinterpret_cast<const char*>(&milliseconds),
                        sizeof(milliseconds));
#else
                    struct timeval limit;
                    limit.tv_sec = timeoutSeconds;
                    limit.tv_usec = 0;
                    setsockopt(
                        socket, SOL_SOCKET, SO_RCVTIMEO,
                        &limit, sizeof(limit));
                    setsockopt(
                        socket, SOL_SOCKET, SO_SNDTIMEO,
                        &limit, sizeof(limit));
#endif
                }
#endif

                if (::connect(
                        socket, info->ai_addr,
                        static_cast<int>(info->ai_addrlen)) == 0)
                {
                    connected = true;
                    break;
                }

                closeSocket(socket);
                socket = InvalidSocket;
            }

            freeaddrinfo(resolved);

            if (!connected)
            {
                errorOut = "could not connect to host: " + url.host;
                return false;
            }

            if (!url.secure)
                return true;

            SSL_CTX* context =
                SSL_CTX_new(TLS_client_method());

            if (context == nullptr)
            {
                errorOut = "could not create TLS context";
                return false;
            }

            SSL_CTX_set_default_verify_paths(context);

            ssl = SSL_new(context);
            SSL_CTX_free(context);

            if (ssl == nullptr)
            {
                errorOut = "could not create TLS session";
                return false;
            }

            SSL_set_fd(ssl, static_cast<int>(socket));
            SSL_set_tlsext_host_name(ssl, url.host.c_str());

            if (allowInsecureTls)
                SSL_set_verify(ssl, SSL_VERIFY_NONE, nullptr);
            else
                SSL_set_verify(ssl, SSL_VERIFY_PEER, nullptr);

            if (SSL_connect(ssl) != 1)
            {
                errorOut = "TLS handshake failed: " + sslLastError();
                SSL_free(ssl);
                ssl = nullptr;
                return false;
            }

            if (!allowInsecureTls)
            {
                if (SSL_get_verify_result(ssl) != X509_V_OK)
                {
                    errorOut =
                        "TLS certificate verification failed for "
                        "host: " + url.host;
                    SSL_free(ssl);
                    ssl = nullptr;
                    return false;
                }

                certificateVerified = true;
            }

            return true;
        }

        bool Connection::sendAll(
            const std::string& data,
            std::string& errorOut)
        {
            size_t sent = 0;

            while (sent < data.size())
            {
                int result = 0;

                if (ssl != nullptr)
                {
                    result = SSL_write(
                        ssl, data.data() + sent,
                        static_cast<int>(data.size() - sent));
                }
                else
                {
                    result = static_cast<int>(::send(
                        socket, data.data() + sent,
                        data.size() - sent, 0));
                }

                if (result <= 0)
                {
                    timedOut = (errno == EAGAIN || errno == EWOULDBLOCK);
                    errorOut = "send failed on HTTP connection";
                    return false;
                }

                sent += static_cast<size_t>(result);
            }

            return true;
        }

        int Connection::receive(uint8_t* buffer, size_t length)
        {
            int result = 0;

            if (ssl != nullptr)
            {
                result = SSL_read(
                    ssl, buffer, static_cast<int>(length));
            }
            else
            {
                result = static_cast<int>(::recv(
                    socket,
                    reinterpret_cast<char*>(buffer),
                    length, 0));
            }

            if (result < 0)
                timedOut = true;

            return result;
        }

        void Connection::disconnect()
        {
            if (ssl != nullptr)
            {
                SSL_shutdown(ssl);
                SSL_free(ssl);
                ssl = nullptr;
            }

            if (socket != InvalidSocket)
            {
                closeSocket(socket);
                socket = InvalidSocket;
            }
        }

        // Buffered reader over a Connection for header parsing.
        class BufferedReader
        {
        public:
            explicit BufferedReader(Connection& connectionRef)
                : connection(connectionRef),
                  position(0),
                  filled(0),
                  eof(false)
            {
            }

            bool readLine(std::string& lineOut)
            {
                lineOut.clear();

                while (true)
                {
                    for (size_t i = position; i < filled; ++i)
                    {
                        if (buffer[i] == '\n')
                        {
                            lineOut.append(
                                reinterpret_cast<const char*>(
                                    buffer + position),
                                i - position);
                            position = i + 1;

                            while (!lineOut.empty() &&
                                lineOut[lineOut.size() - 1] == '\r')
                                lineOut.erase(lineOut.size() - 1);

                            return true;
                        }
                    }

                    if (!lineOut.empty() || filled > 0)
                    {
                        lineOut.append(
                            reinterpret_cast<const char*>(
                                buffer + position),
                            filled - position);
                    }

                    position = 0;
                    filled = 0;

                    if (eof)
                    {
                        // Deliver a final line without terminator.
                        return !lineOut.empty();
                    }

                    const int got = connection.receive(
                        buffer, sizeof(buffer));

                    if (got <= 0)
                    {
                        eof = true;
                        continue;
                    }

                    filled = static_cast<size_t>(got);
                }
            }

            // Reads exactly `length` bytes; returns false on EOF or
            // error before the full length was read.
            bool readExact(uint8_t* data, size_t length)
            {
                size_t done = 0;

                while (done < length)
                {
                    if (position < filled)
                    {
                        const size_t available = filled - position;
                        size_t take = length - done;

                        if (take > available)
                            take = available;

                        std::memcpy(data + done, buffer + position, take);
                        position += take;
                        done += take;
                        continue;
                    }

                    if (eof)
                        return false;

                    const int got = connection.receive(
                        buffer, sizeof(buffer));

                    if (got <= 0)
                    {
                        eof = true;
                        return false;
                    }

                    position = 0;
                    filled = static_cast<size_t>(got);
                }

                return true;
            }

            // Reads up to `length` bytes; returns count (0 = EOF).
            size_t readSome(uint8_t* data, size_t length)
            {
                if (position < filled)
                {
                    const size_t available = filled - position;
                    size_t take = length;

                    if (take > available)
                        take = available;

                    std::memcpy(data, buffer + position, take);
                    position += take;
                    return take;
                }

                if (eof)
                    return 0;

                const int got = connection.receive(data, length);

                if (got <= 0)
                {
                    eof = true;
                    return 0;
                }

                return static_cast<size_t>(got);
            }

            bool atEof() const
            {
                return eof && position >= filled;
            }

            bool sawError() const
            {
                return connection.wasTimedOut();
            }

        private:
            BufferedReader(const BufferedReader&);
            BufferedReader& operator=(const BufferedReader&);

            Connection& connection;
            uint8_t buffer[16384];
            size_t position;
            size_t filled;
            bool eof;
        };

        struct ResponseHeaders
        {
            long status;
            bool hasContentLength;
            uint64_t contentLength;
            bool chunked;
            std::string location;
            std::string contentType;
            std::string contentRange;

            ResponseHeaders()
                : status(0),
                  hasContentLength(false),
                  contentLength(0),
                  chunked(false)
            {
            }
        };

        bool parseStatusLine(
            const std::string& line,
            long& statusOut,
            std::string& errorOut)
        {
            // Expect: HTTP/1.x <status> <reason>
            if (line.compare(0, 5, "HTTP/") != 0)
            {
                errorOut = "malformed HTTP status line";
                return false;
            }

            size_t space = line.find(' ');

            if (space == std::string::npos)
            {
                errorOut = "malformed HTTP status line";
                return false;
            }

            size_t statusStart = space + 1;
            size_t statusEnd = statusStart;

            while (statusEnd < line.size() &&
                std::isdigit(
                    static_cast<unsigned char>(line[statusEnd])))
                ++statusEnd;

            if (statusEnd == statusStart)
            {
                errorOut = "malformed HTTP status code";
                return false;
            }

            statusOut = std::strtol(
                line.substr(statusStart, statusEnd - statusStart)
                    .c_str(),
                nullptr, 10);
            return true;
        }
    }

    bool parseUrl(
        const std::string& url,
        ParsedUrl& parsedOut,
        std::string& errorOut)
    {
        parsedOut = ParsedUrl();

        size_t schemeEnd = 0;

        if (url.compare(0, 8, "https://") == 0)
        {
            parsedOut.secure = true;
            parsedOut.port = 443;
            schemeEnd = 8;
        }
        else if (url.compare(0, 7, "http://") == 0)
        {
            parsedOut.secure = false;
            parsedOut.port = 80;
            schemeEnd = 7;
        }
        else
        {
            errorOut = "unsupported URL scheme (http/https only)";
            return false;
        }

        const size_t hostStart = schemeEnd;
        size_t hostEnd = url.find('/', hostStart);

        if (hostEnd == std::string::npos)
        {
            parsedOut.host = url.substr(hostStart);
            parsedOut.path = "/";
        }
        else
        {
            parsedOut.host =
                url.substr(hostStart, hostEnd - hostStart);
            parsedOut.path = url.substr(hostEnd);
        }

        if (parsedOut.host.empty())
        {
            errorOut = "URL has empty host";
            return false;
        }

        const size_t portSeparator =
            parsedOut.host.find(':');

        if (portSeparator != std::string::npos)
        {
            const std::string portText =
                parsedOut.host.substr(portSeparator + 1);
            parsedOut.host = parsedOut.host.substr(0, portSeparator);

            char* end = nullptr;
            const long portValue =
                std::strtol(portText.c_str(), &end, 10);

            if (end == nullptr || *end != '\0' ||
                portValue <= 0 || portValue > 65535)
            {
                errorOut = "invalid port in URL";
                return false;
            }

            parsedOut.port = static_cast<int>(portValue);
        }

        if (parsedOut.path.empty())
            parsedOut.path = "/";

        return true;
    }

    bool httpGet(
        const std::string& url,
        const HttpRequestOptions& options,
        HttpResult& result,
        HttpBodySink sink,
        void* sinkContext,
        std::string& errorOut)
    {
        result = HttpResult();
        errorOut.clear();

        std::string currentUrl = url;
        const int maximumRedirects = 5;

        for (int attempt = 0; attempt <= maximumRedirects; ++attempt)
        {
            ParsedUrl parsed;

            if (!parseUrl(currentUrl, parsed, errorOut))
                return false;

            Connection connection;

            if (!connection.connectTo(
                    parsed,
                    options.timeoutSeconds,
                    options.allowInsecureTls,
                    result.tlsCertificateVerified,
                    errorOut))
                return false;

            std::string request = "GET " + parsed.path +
                " HTTP/1.1\r\n";
            request += "Host: " + parsed.host;

            const bool defaultPort =
                (parsed.secure && parsed.port == 443) ||
                (!parsed.secure && parsed.port == 80);

            if (!defaultPort)
            {
                char portText[16];
                std::snprintf(
                    portText, sizeof(portText), ":%d", parsed.port);
                request += portText;
            }

            request += "\r\nUser-Agent: bfa-cdn-downloader/1.0\r\n";
            request += "Accept: */*\r\n";
            request += "Connection: close\r\n";

            if (options.hasRange)
            {
                char rangeText[96];
                std::snprintf(
                    rangeText, sizeof(rangeText),
                    "Range: bytes=%llu-%llu\r\n",
                    static_cast<unsigned long long>(
                        options.rangeStart),
                    static_cast<unsigned long long>(
                        options.rangeEnd));
                request += rangeText;
            }

            request += "\r\n";

            if (!connection.sendAll(request, errorOut))
                return false;

            BufferedReader reader(connection);

            std::string statusLine;

            if (!reader.readLine(statusLine))
            {
                if (connection.wasTimedOut())
                    errorOut = "timed out waiting for response";
                else
                    errorOut = "connection closed before status line";

                return false;
            }

            ResponseHeaders headers;

            if (!parseStatusLine(
                    statusLine, headers.status, errorOut))
                return false;

            std::string headerLine;

            while (reader.readLine(headerLine))
            {
                if (headerLine.empty())
                    break;

                const size_t colon = headerLine.find(':');

                if (colon == std::string::npos)
                    continue;

                const std::string name = toLowerCopy(
                    trimCopy(headerLine.substr(0, colon)));
                const std::string value =
                    trimCopy(headerLine.substr(colon + 1));

                if (name == "content-length")
                {
                    char* end = nullptr;
                    const unsigned long long length =
                        strtoull(value.c_str(), &end, 10);

                    if (end != nullptr && *end == '\0')
                    {
                        headers.hasContentLength = true;
                        headers.contentLength = length;
                    }
                }
                else if (name == "transfer-encoding")
                {
                    if (toLowerCopy(value).find("chunked") !=
                        std::string::npos)
                        headers.chunked = true;
                }
                else if (name == "location")
                {
                    headers.location = value;
                }
                else if (name == "content-type")
                {
                    headers.contentType = value;
                }
                else if (name == "content-range")
                {
                    headers.contentRange = value;
                }
            }

            result.status = headers.status;
            result.contentType = headers.contentType;
            result.contentRange = headers.contentRange;

            const bool redirect =
                headers.status == 301 || headers.status == 302 ||
                headers.status == 303 || headers.status == 307 ||
                headers.status == 308;

            if (redirect)
            {
                if (headers.location.empty())
                {
                    errorOut = "redirect without Location header";
                    return false;
                }

                if (attempt == maximumRedirects)
                {
                    errorOut = "too many redirects";
                    return false;
                }

                // Resolve relative redirects.
                if (headers.location.compare(0, 7, "http://") == 0 ||
                    headers.location.compare(0, 8, "https://") == 0)
                {
                    currentUrl = headers.location;
                }
                else
                {
                    ParsedUrl base;
                    std::string baseError;

                    if (!parseUrl(currentUrl, base, baseError))
                    {
                        errorOut = baseError;
                        return false;
                    }

                    std::string scheme = "http://";

                    if (base.secure)
                        scheme = "https://";

                    currentUrl = scheme + base.host;

                    const bool defaultPort =
                        (base.secure && base.port == 443) ||
                        (!base.secure && base.port == 80);

                    if (!defaultPort)
                    {
                        char portText[16];
                        std::snprintf(
                            portText, sizeof(portText),
                            ":%d", base.port);
                        currentUrl += portText;
                    }

                    if (headers.location[0] == '/')
                        currentUrl += headers.location;
                    else
                        currentUrl += "/" + headers.location;
                }

                continue;
            }

            if (headers.status < 200 || headers.status > 299)
            {
                char statusText[64];
                std::snprintf(
                    statusText, sizeof(statusText), "%ld",
                    headers.status);
                errorOut =
                    std::string("HTTP error status ") + statusText;
                return false;
            }

            // Transfer the body to the sink.
            uint64_t transferred = 0;
            uint8_t chunk[16384];
            bool aborted = false;
            bool transferError = false;

            if (headers.chunked)
            {
                while (true)
                {
                    std::string sizeLine;

                    if (!reader.readLine(sizeLine))
                    {
                        transferError = true;
                        break;
                    }

                    // Strip chunk extensions.
                    const size_t semicolon = sizeLine.find(';');

                    if (semicolon != std::string::npos)
                        sizeLine = sizeLine.substr(0, semicolon);

                    char* end = nullptr;
                    const unsigned long long chunkSize = strtoull(
                        trimCopy(sizeLine).c_str(), &end, 16);

                    if (end == nullptr ||
                        *end != '\0')
                    {
                        transferError = true;
                        break;
                    }

                    if (chunkSize == 0)
                    {
                        // Consume trailing CRLF/trailers loosely.
                        std::string trailer;
                        while (reader.readLine(trailer))
                        {
                            if (trailer.empty())
                                break;
                        }

                        break;
                    }

                    uint64_t remaining = chunkSize;

                    while (remaining > 0)
                    {
                        size_t want = sizeof(chunk);

                        if (want > remaining)
                            want = static_cast<size_t>(remaining);

                        if (!reader.readExact(chunk, want))
                        {
                            transferError = true;
                            break;
                        }

                        if (sink != nullptr &&
                            !sink(chunk, want, sinkContext))
                        {
                            aborted = true;
                            break;
                        }

                        transferred += want;
                        remaining -= want;
                    }

                    if (transferError || aborted)
                        break;

                    // Each chunk is followed by CRLF.
                    uint8_t crlf[2];

                    if (!reader.readExact(crlf, 2))
                    {
                        transferError = true;
                        break;
                    }
                }
            }
            else if (headers.hasContentLength)
            {
                uint64_t remaining = headers.contentLength;

                while (remaining > 0)
                {
                    size_t want = sizeof(chunk);

                    if (static_cast<uint64_t>(want) > remaining)
                        want = static_cast<size_t>(remaining);

                    if (!reader.readExact(chunk, want))
                    {
                        transferError = true;
                        break;
                    }

                    if (sink != nullptr &&
                        !sink(chunk, want, sinkContext))
                    {
                        aborted = true;
                        break;
                    }

                    transferred += want;
                    remaining -= want;
                }
            }
            else
            {
                while (true)
                {
                    const size_t got =
                        reader.readSome(chunk, sizeof(chunk));

                    if (got == 0)
                        break;

                    if (sink != nullptr &&
                        !sink(chunk, got, sinkContext))
                    {
                        aborted = true;
                        break;
                    }

                    transferred += got;
                }
            }

            result.bodyBytes = transferred;

            if (aborted)
            {
                errorOut = "transfer aborted by caller";
                return false;
            }

            if (transferError)
            {
                if (connection.wasTimedOut())
                    errorOut = "timed out during body transfer";
                else
                    errorOut =
                        "connection closed before body was complete";

                return false;
            }

            result.finalUrl = currentUrl;
            return true;
        }

        errorOut = "too many redirects";
        return false;
    }

    namespace
    {
        struct BufferSinkContext
        {
            std::vector<uint8_t>* body;
            uint64_t maxBytes;
            bool overflow;
        };

        bool bufferSink(
            const uint8_t* data,
            size_t length,
            void* context)
        {
            BufferSinkContext* bufferContext =
                static_cast<BufferSinkContext*>(context);

            if (bufferContext->maxBytes > 0 &&
                bufferContext->body->size() + length >
                    bufferContext->maxBytes)
            {
                bufferContext->overflow = true;
                return false;
            }

            bufferContext->body->insert(
                bufferContext->body->end(),
                data, data + length);
            return true;
        }
    }

    bool httpGetToBuffer(
        const std::string& url,
        const HttpRequestOptions& options,
        HttpResult& result,
        std::vector<uint8_t>& bodyOut,
        uint64_t maxBytes,
        std::string& errorOut)
    {
        bodyOut.clear();

        BufferSinkContext context;
        context.body = &bodyOut;
        context.maxBytes = maxBytes;
        context.overflow = false;

        const bool ok = httpGet(
            url, options, result, bufferSink, &context, errorOut);

        if (!ok && context.overflow)
            errorOut = "response body exceeds the configured cap";

        return ok;
    }

    bool httpGetToString(
        const std::string& url,
        const HttpRequestOptions& options,
        HttpResult& result,
        std::string& bodyOut,
        uint64_t maxBytes,
        std::string& errorOut)
    {
        std::vector<uint8_t> body;

        if (!httpGetToBuffer(
                url, options, result, body, maxBytes, errorOut))
            return false;

        bodyOut.assign(body.begin(), body.end());
        return true;
    }
}
