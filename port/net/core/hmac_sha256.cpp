// port/net: see hmac_sha256.hpp.
#include "hmac_sha256.hpp"
#include <string.h>

namespace
{
const uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

uint32_t Rotr(uint32_t x, int n)
{
    return x >> n | x << (32 - n);
}

struct Sha
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block[64];
    size_t used = 0;
    uint64_t bytes = 0;

    void Compress()
    {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
        {
            w[i] = (uint32_t)block[4 * i] << 24 | (uint32_t)block[4 * i + 1] << 16 | (uint32_t)block[4 * i + 2] << 8 | block[4 * i + 3];
        }
        for (int i = 16; i < 64; i++)
        {
            const uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ w[i - 15] >> 3;
            const uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ w[i - 2] >> 10;
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t v[8];
        memcpy(v, h, sizeof(v));
        for (int i = 0; i < 64; i++)
        {
            const uint32_t t1 = v[7] + (Rotr(v[4], 6) ^ Rotr(v[4], 11) ^ Rotr(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + kK[i] + w[i];
            const uint32_t t2 = (Rotr(v[0], 2) ^ Rotr(v[0], 13) ^ Rotr(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 7 * sizeof(uint32_t));
            v[4] += t1;
            v[0] = t1 + t2;
        }
        for (int i = 0; i < 8; i++)
        {
            h[i] += v[i];
        }
    }

    void Add(const uint8_t* data, size_t size)
    {
        bytes += size;
        while (size)
        {
            const size_t n = size < 64 - used ? size : 64 - used;
            memcpy(block + used, data, n);
            used += n;
            data += n;
            size -= n;
            if (used == 64)
            {
                Compress();
                used = 0;
            }
        }
    }

    void Finish(uint8_t out[32])
    {
        const uint64_t bits = bytes * 8;
        const uint8_t one = 0x80, zero = 0;
        Add(&one, 1);
        while (used != 56)
        {
            Add(&zero, 1);
        }
        uint8_t length[8];
        for (int i = 0; i < 8; i++)
        {
            length[i] = (uint8_t)(bits >> (56 - 8 * i));
        }
        Add(length, 8);
        for (int i = 0; i < 32; i++)
        {
            out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
        }
    }
};
} // namespace

void net::Sha256(const uint8_t* data, size_t size, uint8_t out[32])
{
    Sha s;
    s.Add(data, size);
    s.Finish(out);
}

void net::HmacSha256(const uint8_t* key, size_t keySize, const uint8_t* data, size_t size, uint8_t out[32])
{
    uint8_t k[64] = {};
    if (keySize > 64)
    {
        Sha256(key, keySize, k);
    }
    else
    {
        memcpy(k, key, keySize);
    }
    uint8_t pad[64];
    for (int i = 0; i < 64; i++)
    {
        pad[i] = k[i] ^ 0x36;
    }
    Sha inner;
    inner.Add(pad, 64);
    inner.Add(data, size);
    uint8_t digest[32];
    inner.Finish(digest);
    for (int i = 0; i < 64; i++)
    {
        pad[i] = k[i] ^ 0x5c;
    }
    Sha outer;
    outer.Add(pad, 64);
    outer.Add(digest, 32);
    outer.Finish(out);
}
