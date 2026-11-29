#pragma once

// Bob Jenkins' lookup3 byte-oriented hash functions, in the exact form
// CascLib verifies the local index guards with (dep/CascLib/src/
// jenkins/lookup3.c). The byte-wise path from lookup3 is reproduced
// here so the downloader stays independent of CascLib while producing
// bit-identical hashes. Values are computed on bytes, never by
// reinterpreting unaligned memory, so behaviour is identical on every
// architecture.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bfa_cdn_downloader
{
    namespace jenkins
    {
        inline uint32_t rotateLeft(uint32_t value, uint32_t bits)
        {
            return (value << bits) | (value >> (32 - bits));
        }

        inline void mix(uint32_t& a, uint32_t& b, uint32_t& c)
        {
            a -= c; a ^= rotateLeft(c, 4);  c += b;
            b -= a; b ^= rotateLeft(a, 6);  a += c;
            c -= b; c ^= rotateLeft(b, 8);  b += a;
            a -= c; a ^= rotateLeft(c, 16); c += b;
            b -= a; b ^= rotateLeft(a, 19); a += c;
            c -= b; c ^= rotateLeft(b, 4);  b += a;
        }

        inline void finalMix(uint32_t& a, uint32_t& b, uint32_t& c)
        {
            c ^= b; c -= rotateLeft(b, 14);
            a ^= c; a -= rotateLeft(c, 11);
            b ^= a; b -= rotateLeft(a, 25);
            c ^= b; c -= rotateLeft(b, 16);
            a ^= c; a -= rotateLeft(c, 4);
            b ^= a; b -= rotateLeft(a, 14);
            c ^= b; c -= rotateLeft(b, 24);
        }

        // Two-value variant: *primary and *secondary are seeds on input
        // and the hash values on output.
        inline void hashlittle2(
            const void* key,
            size_t length,
            uint32_t* primary,
            uint32_t* secondary)
        {
            const uint8_t* k = static_cast<const uint8_t*>(key);
            uint32_t a = 0;
            uint32_t b = 0;
            uint32_t c = 0;

            a = b = c = 0xdeadbeef + static_cast<uint32_t>(length) +
                *primary;
            c += *secondary;

            while (length > 12)
            {
                a += static_cast<uint32_t>(k[0]) |
                    (static_cast<uint32_t>(k[1]) << 8) |
                    (static_cast<uint32_t>(k[2]) << 16) |
                    (static_cast<uint32_t>(k[3]) << 24);
                b += static_cast<uint32_t>(k[4]) |
                    (static_cast<uint32_t>(k[5]) << 8) |
                    (static_cast<uint32_t>(k[6]) << 16) |
                    (static_cast<uint32_t>(k[7]) << 24);
                c += static_cast<uint32_t>(k[8]) |
                    (static_cast<uint32_t>(k[9]) << 8) |
                    (static_cast<uint32_t>(k[10]) << 16) |
                    (static_cast<uint32_t>(k[11]) << 24);
                mix(a, b, c);
                length -= 12;
                k += 12;
            }

            switch (length)
            {
            case 12: c += static_cast<uint32_t>(k[11]) << 24; // fall through
            case 11: c += static_cast<uint32_t>(k[10]) << 16; // fall through
            case 10: c += static_cast<uint32_t>(k[9]) << 8;   // fall through
            case 9:  c += static_cast<uint32_t>(k[8]);        // fall through
            case 8:  b += static_cast<uint32_t>(k[7]) << 24;  // fall through
            case 7:  b += static_cast<uint32_t>(k[6]) << 16;  // fall through
            case 6:  b += static_cast<uint32_t>(k[5]) << 8;   // fall through
            case 5:  b += static_cast<uint32_t>(k[4]);        // fall through
            case 4:  a += static_cast<uint32_t>(k[3]) << 24;  // fall through
            case 3:  a += static_cast<uint32_t>(k[2]) << 16;  // fall through
            case 2:  a += static_cast<uint32_t>(k[1]) << 8;   // fall through
            case 1:  a += static_cast<uint32_t>(k[0]);
                break;
            case 0:
                *primary = c;
                *secondary = b;
                return;
            }

            finalMix(a, b, c);
            *primary = c;
            *secondary = b;
        }

        // Single-value variant: equal to hashlittle2 with a zero
        // secondary seed, returning the primary hash.
        inline uint32_t hashlittle(
            const void* key,
            size_t length,
            uint32_t initval = 0)
        {
            uint32_t primary = initval;
            uint32_t secondary = 0;

            hashlittle2(key, length, &primary, &secondary);
            return primary;
        }
    }
}
