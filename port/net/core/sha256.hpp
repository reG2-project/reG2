// port/net core: SHA-256 (FIPS 180-4), a map file's identity (port/docs/netcode.md, "Map downloads")
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

namespace net
{
struct Sha256
{
    uint8_t b[32] = {};
    bool operator==(const Sha256& o) const;
    bool operator!=(const Sha256& o) const { return !(*this == o); }
    bool operator<(const Sha256& o) const;
    bool Empty() const; // all zero: none
    std::string Hex() const; // 64 lowercase hex digits
};

class Sha256Hasher
{
  public:
    Sha256Hasher();
    void Update(const void* data, size_t size);
    Sha256 Final();

  private:
    void Block(const uint8_t* p);
    uint32_t mState[8];
    uint8_t mBuffer[64];
    size_t mUsed = 0;
    uint64_t mBytes = 0;
};

Sha256 HashBytes(const void* data, size_t size);
} // namespace net
