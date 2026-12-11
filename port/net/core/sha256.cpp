// port/net core: see sha256.hpp.
#include "sha256.hpp"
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

inline uint32_t Rotr(uint32_t x, int n)
{
    return (x >> n) | (x << (32 - n));
}
} // namespace

bool net::Sha256::operator==(const Sha256& o) const
{
    return memcmp(b, o.b, sizeof(b)) == 0;
}

bool net::Sha256::operator<(const Sha256& o) const
{
    return memcmp(b, o.b, sizeof(b)) < 0;
}

bool net::Sha256::Empty() const
{
    return *this == Sha256();
}

std::string net::Sha256::Hex() const
{
    static const char kDigits[] = "0123456789abcdef";
    std::string s;
    for (uint8_t v : b)
    {
        s += kDigits[v >> 4];
        s += kDigits[v & 15];
    }
    return s;
}

net::Sha256Hasher::Sha256Hasher()
{
    const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(mState, init, sizeof(mState));
}

void net::Sha256Hasher::Block(const uint8_t* p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
    {
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (int i = 16; i < 64; i++)
    {
        const uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = mState[0], b = mState[1], c = mState[2], d = mState[3], e = mState[4], f = mState[5], g = mState[6], h = mState[7];
    for (int i = 0; i < 64; i++)
    {
        const uint32_t t1 = h + (Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
        const uint32_t t2 = (Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    mState[0] += a;
    mState[1] += b;
    mState[2] += c;
    mState[3] += d;
    mState[4] += e;
    mState[5] += f;
    mState[6] += g;
    mState[7] += h;
}

void net::Sha256Hasher::Update(const void* data, size_t size)
{
    const uint8_t* p = (const uint8_t*)data;
    mBytes += size;
    while (size)
    {
        if (mUsed == 0 && size >= 64)
        {
            Block(p);
            p += 64;
            size -= 64;
            continue;
        }
        const size_t n = size < 64 - mUsed ? size : 64 - mUsed;
        memcpy(mBuffer + mUsed, p, n);
        mUsed += n;
        p += n;
        size -= n;
        if (mUsed == 64)
        {
            Block(mBuffer);
            mUsed = 0;
        }
    }
}

net::Sha256 net::Sha256Hasher::Final()
{
    const uint64_t bits = mBytes * 8;
    const uint8_t one = 0x80, zero = 0;
    Update(&one, 1);
    while (mUsed != 56)
    {
        Update(&zero, 1);
    }
    uint8_t length[8];
    for (int i = 0; i < 8; i++)
    {
        length[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    Update(length, 8);
    Sha256 out;
    for (int i = 0; i < 8; i++)
    {
        out.b[4 * i] = (uint8_t)(mState[i] >> 24);
        out.b[4 * i + 1] = (uint8_t)(mState[i] >> 16);
        out.b[4 * i + 2] = (uint8_t)(mState[i] >> 8);
        out.b[4 * i + 3] = (uint8_t)mState[i];
    }
    return out;
}

net::Sha256 net::HashBytes(const void* data, size_t size)
{
    Sha256Hasher h;
    h.Update(data, size);
    return h.Final();
}
