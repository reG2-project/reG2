// port/net: the coordinator's UDP messages as port/net/coordinator/README.md ("UDP wire format") gives them, for the
// server's listing (listing.cpp) and the joiner's punch transport (enet_transport.cpp). Little-endian, read byte by byte.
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
    kPunchAsk = 7,
    kPunchReply = 8,
    kPunchTo = 9,
    kPunch = 10,
    kPunchDone = 11,
    kCookie = 12,
    kGoodbye = 13,
};
const uint8_t kVersion = 1;
const size_t kAckSize = 33;
const size_t kProbeSize = 13;
const size_t kCookieSize = 17;
const size_t kPunchAskSize = 48;
const size_t kPunchReplySize = 16; // before the LAN addresses
const size_t kPunchDoneSize = 12;
const size_t kInfoRequestSize = 112; // the largest info answer fits: 10 bytes and three strings of 32, 20 and 40
const size_t kCodeSize = 6;
const char* const kCodeAlphabet = "23456789ABCDEFGHJKMNPQRSTUVWXYZ"; // the coordinator's (registry.go)
const size_t kLanMax = 4; // LAN addresses in a heartbeat, a punch reply or a punch-to
const size_t kPunchAskLanMax = 3;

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

// An IPv4 address as the wire has it: its 4 bytes in network order, then the port
inline void PutAddress(std::vector<uint8_t>& b, const RawAddress& a)
{
    PutBytes(b, &a.host, 4);
    Put16(b, a.port);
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

inline bool ValidCode(const uint8_t* code)
{
    for (size_t i = 0; i < kCodeSize; i++)
    {
        if (!code[i] || !strchr(kCodeAlphabet, code[i]))
        {
            return false;
        }
    }
    return true;
}

// A LAN's address: 10/8, 172.16/12, 192.168/16 (RFC 1918), 100.64/10 (a provider's NAT) or 169.254/16 (link-local)
inline bool IsPrivate(uint32_t networkOrderHost)
{
    const uint8_t* b = (const uint8_t*)&networkOrderHost;
    return b[0] == 10 || (b[0] == 172 && (b[1] & 0xF0) == 16) || (b[0] == 192 && b[1] == 168) || (b[0] == 100 && (b[1] & 0xC0) == 64) ||
           (b[0] == 169 && b[1] == 254);
}

// A count byte and that many addresses at <p>: the count, 0 if it is over <max> or they don't fit before <end>
inline size_t LanCount(const uint8_t* p, const uint8_t* end, size_t max)
{
    return p < end && p[0] <= max && (size_t)(end - p) >= 1 + 6 * (size_t)p[0] ? p[0] : 0;
}
} // namespace wire
} // namespace net
