#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <openssl/evp.h>

namespace bfa_cdn_downloader
{
    inline std::string toHexLower(const unsigned char* data, size_t length)
    {
        static const char digits[] = "0123456789abcdef";
        std::string result;
        result.reserve(length * 2);

        for (size_t i = 0; i < length; ++i)
        {
            result.push_back(digits[(data[i] >> 4) & 0x0F]);
            result.push_back(digits[data[i] & 0x0F]);
        }

        return result;
    }

    inline bool computeMd5(
        const void* data,
        size_t size,
        unsigned char (&digest)[16])
    {
        EVP_MD_CTX* context = EVP_MD_CTX_new();

        if (context == nullptr)
            return false;

        bool ok = EVP_DigestInit_ex(context, EVP_md5(), nullptr) == 1 &&
            EVP_DigestUpdate(context, data, size) == 1;

        unsigned int length = 0;

        if (ok)
            ok = EVP_DigestFinal_ex(context, digest, &length) == 1 &&
                length == 16;

        EVP_MD_CTX_free(context);
        return ok;
    }

    inline bool computeMd5(
        const std::vector<uint8_t>& data,
        unsigned char (&digest)[16])
    {
        return computeMd5(data.data(), data.size(), digest);
    }

    inline bool computeMd5Hex(
        const std::vector<uint8_t>& data,
        std::string& hexOut)
    {
        unsigned char digest[16];

        if (!computeMd5(data, digest))
            return false;

        hexOut = toHexLower(digest, 16);
        return true;
    }

    inline bool computeSha256Hex(
        const std::vector<uint8_t>& data,
        std::string& hexOut)
    {
        EVP_MD_CTX* context = EVP_MD_CTX_new();

        if (context == nullptr)
            return false;

        bool ok =
            EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1 &&
            EVP_DigestUpdate(context, data.data(), data.size()) == 1;

        unsigned char digest[EVP_MAX_MD_SIZE];
        unsigned int length = 0;

        if (ok)
            ok = EVP_DigestFinal_ex(context, digest, &length) == 1;

        EVP_MD_CTX_free(context);

        if (!ok)
            return false;

        hexOut = toHexLower(digest, length);
        return true;
    }

    // Incremental MD5 hasher for streaming verification.
    class Md5Streamer
    {
    public:
        Md5Streamer()
            : context(EVP_MD_CTX_new())
        {
            if (context != nullptr)
                EVP_DigestInit_ex(context, EVP_md5(), nullptr);
        }

        ~Md5Streamer()
        {
            if (context != nullptr)
                EVP_MD_CTX_free(context);
        }

        void update(const uint8_t* data, size_t length)
        {
            if (context != nullptr)
                EVP_DigestUpdate(context, data, length);
        }

        bool finish(std::string& hexOut)
        {
            if (context == nullptr)
                return false;

            unsigned char digest[16];
            unsigned int length = 0;

            if (EVP_DigestFinal_ex(context, digest, &length) != 1)
                return false;

            hexOut = toHexLower(digest, length);
            return true;
        }

    private:
        Md5Streamer(const Md5Streamer&);
        Md5Streamer& operator=(const Md5Streamer&);

        EVP_MD_CTX* context;
    };
}
