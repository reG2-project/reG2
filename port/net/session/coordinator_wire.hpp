// port/net: the coordinator's UDP messages as port/net/coordinator/README.md ("UDP wire format") gives them, for the
// server's listing (listing.cpp). Little-endian, read byte by byte.
#pragma once
#include "../transport/transport.hpp"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <string>
#include <vector>

namespace net
{
namespace wire
{
enum Message
{
    kHeartbeat = 1,
    kAck = 2,
    kProbe = 3,
    kProbeReply = 4,
    kInfoRequest = 5,
    kInfo = 6,
    kCookie = 12,
    kGoodbye = 13,
};
const uint8_t kVersion = 2;
const size_t kAckSize = 25;
const size_t kProbeSize = 13;
const size_t kCookieSize = 17;
const size_t kInfoRequestSize = 112; // the largest info answer fits: 10 bytes and three strings of 32, 20 and 40
const uint8_t kFlagPassword = 1, kFlagPrivate = 2; // a heartbeat's flags; an info's has the password bit

// The message's type, 0 if it isn't one of the coordinator's
inline int Type(const uint8_t* data, size_t size)
{
    return size > sizeof(kRawMagic) && !memcmp(data, kRawMagic, sizeof(kRawMagic)) ? data[4] : 0;
}

inline void Header(std::vector<uint8_t>& b, uint8_t type)
{
    b.assign(kRawMagic, kRawMagic + sizeof(kRawMagic));
    b.push_back(type);
}

inline void Put16(std::vector<uint8_t>& b, uint16_t v)
{
    b.push_back((uint8_t)v);
    b.push_back((uint8_t)(v >> 8));
}

inline void Put32(std::vector<uint8_t>& b, uint32_t v)
{
    for (int i = 0; i < 4; i++)
    {
        b.push_back((uint8_t)(v >> (8 * i)));
    }
}

inline void PutBytes(std::vector<uint8_t>& b, const void* data, size_t size)
{
    b.insert(b.end(), (const uint8_t*)data, (const uint8_t*)data + size);
}

inline uint16_t Get16(const uint8_t* p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

inline uint32_t Get32(const uint8_t* p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

inline RawAddress GetAddress(const uint8_t* p)
{
    RawAddress a;
    memcpy(&a.host, p, 4);
    a.port = Get16(p + 4);
    return a;
}

// A length byte and the text, cut to <max>, printable ASCII
inline void PutString(std::vector<uint8_t>& b, const std::string& s, size_t max)
{
    const size_t n = s.size() < max ? s.size() : max;
    b.push_back((uint8_t)n);
    for (size_t i = 0; i < n; i++)
    {
        b.push_back(s[i] >= 0x20 && s[i] <= 0x7E ? (uint8_t)s[i] : '?');
    }
}

inline bool GetString(const uint8_t*& p, const uint8_t* end, std::string* s)
{
    if (p >= end || end - p < 1 + p[0])
    {
        return false;
    }
    s->clear();
    for (int i = 1; i <= p[0]; i++)
    {
        s->push_back(p[i] >= 0x20 && p[i] <= 0x7E ? (char)p[i] : '?');
    }
    p += 1 + p[0];
    return true;
}

struct Ack
{
    uint32_t nonce = 0;
    bool reachable = false, listed = false;
    int interval = 0; // seconds
    uint8_t token[8] = {};
    RawAddress address; // ours as the coordinator sees it, with the port it probes
};

inline bool ParseAck(const uint8_t* data, size_t size, Ack* a)
{
    if (Type(data, size) != kAck || size < kAckSize)
    {
        return false;
    }
    a->nonce = Get32(data + 5);
    a->reachable = data[9] & 1;
    a->listed = (data[9] & 2) != 0;
    a->interval = data[10];
    memcpy(a->token, data + 11, 8);
    a->address = GetAddress(data + 19);
    return true;
}

inline bool ParseCookie(const uint8_t* data, size_t size, uint32_t* nonce, uint8_t cookie[8])
{
    if (Type(data, size) != kCookie || size < kCookieSize)
    {
        return false;
    }
    *nonce = Get32(data + 5);
    memcpy(cookie, data + 9, 8);
    return true;
}

} // namespace wire
} // namespace net
