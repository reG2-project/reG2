// port/net (port/docs/netcode.md, "Hosting a game"): see listing.hpp. The wire format is the coordinator's README's.
#include "listing.hpp"
#include "../cmdline.hpp"
#include <algorithm>
#include <enet/enet.h>
#include <random>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace
{
enum
{
    kHeartbeat = 1,
    kAck = 2,
    kProbe = 3,
    kProbeReply = 4,
    kInfoRequest = 5,
    kInfo = 6,
    kCookie = 12,
};
const uint8_t kWireVersion = 1;
const size_t kAckSize = 25;
const size_t kProbeSize = 13;
const size_t kCookieSize = 17;
const size_t kInfoRequestSize = 112; // the largest info answer fits: 10 bytes and three strings of 32, 20 and 40
const int kNoAnswerS = 3; // no ack this long after the first heartbeat: said once, the heartbeats go on

void Header(std::vector<uint8_t>& b, uint8_t type)
{
    b.assign(net::kRawMagic, net::kRawMagic + sizeof(net::kRawMagic));
    b.push_back(type);
}

void Put32(std::vector<uint8_t>& b, uint32_t v)
{
    for (int i = 0; i < 4; i++)
    {
        b.push_back((uint8_t)(v >> (8 * i)));
    }
}

uint32_t Get32(const uint8_t* p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// A length byte and the text, cut to <max>, printable ASCII
void PutString(std::vector<uint8_t>& b, const std::string& s, size_t max)
{
    const size_t n = std::min(s.size(), max);
    b.push_back((uint8_t)n);
    for (size_t i = 0; i < n; i++)
    {
        b.push_back(s[i] >= 0x20 && s[i] <= 0x7E ? (uint8_t)s[i] : '?');
    }
}

bool GetString(const uint8_t*& p, const uint8_t* end, std::string* s)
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

int Type(const uint8_t* data, size_t size)
{
    return size > sizeof(net::kRawMagic) && !memcmp(data, net::kRawMagic, sizeof(net::kRawMagic)) ? data[4] : 0;
}
} // namespace

std::string net::CoordinatorAddress(const std::string& option)
{
    const char* env = getenv("GTA2_COORDINATOR");
    return !option.empty() ? option : env && *env ? env : kCoordinatorHost;
}

bool net::Listing::Start(Transport* transport, const std::string& coordinator, std::string* error)
{
    mTransport = transport;
    mPublic = !coordinator.empty();
    if (mPublic)
    {
        std::string host;
        uint16_t port = kCoordinatorPort;
        ParseAddress(coordinator, &host, &port);
        ENetAddress address;
        if (enet_address_set_host(&address, host.c_str()) != 0)
        {
            *error = "unknown coordinator " + host;
            return false;
        }
        mCoordinator.host = address.host;
        mCoordinator.port = port;
        mCoordinatorText = host + ":" + std::to_string(port);
        mNonce = std::random_device()();
        mNextHeartbeat = Clock::now();
    }
    mTransport->SetRawHandler([this](const uint8_t* data, size_t size, const RawAddress& from) { OnRaw(data, size, from); });
    return true;
}

void net::Listing::Update(const ListingInfo& info)
{
    mInfo = info;
    const Clock::time_point now = Clock::now();
    if (mPublic && now >= mNextHeartbeat)
    {
        SendHeartbeat(now);
    }
}

void net::Listing::SetPublicPort(uint16_t port)
{
    if (port != mPublicPort)
    {
        mPublicPort = port;
        mNextHeartbeat = Clock::now();
        mCodeAcks = 0; // the coordinator probes the new address: unknown until the ack after next
    }
}

void net::Listing::SendHeartbeat(Clock::time_point now)
{
    if (mUnanswered == (mAcks == 0 ? 1 : 3))
    {
        printf("net: coordinator: no answer from %s\n", mCoordinatorText.c_str());
        mCode.clear(); // its next ack is said again
    }
    std::vector<uint8_t> b;
    Header(b, kHeartbeat);
    b.push_back(kWireVersion);
    Put32(b, mNonce);
    b.push_back((uint8_t)mPublicPort);
    b.push_back((uint8_t)(mPublicPort >> 8));
    b.push_back((uint8_t)std::min(mInfo.players, 255));
    b.push_back((uint8_t)std::min(mInfo.max, 255));
    b.push_back(0); // flags: no password, listed
    PutString(b, mInfo.name, 32);
    PutString(b, mInfo.map, 20);
    PutString(b, mInfo.build, 40);
    b.insert(b.end(), mCookie, mCookie + sizeof(mCookie));
    b.resize(std::max(b.size(), kAckSize)); // the coordinator answers no more bytes than it gets
    mTransport->SendRaw(mCoordinator, b.data(), b.size());
    mUnanswered++;
    mNextHeartbeat = now + std::chrono::seconds(mAcks == 0 && mUnanswered == 1 ? kNoAnswerS : mInterval);
}

bool net::Listing::Allow(int& count, Clock::time_point& second, int max, Clock::time_point now)
{
    if (now - second >= std::chrono::seconds(1))
    {
        second = now;
        count = 0;
    }
    return count++ < max;
}

// A few a second per address (a list asks a second apart), and the sources tracked each second bounded
bool net::Listing::AllowInfo(const RawAddress& from, Clock::time_point now)
{
    if (now - mInfoSecond >= std::chrono::seconds(1))
    {
        mInfoSecond = now;
        mInfoSources.clear();
    }
    const uint64_t key = (uint64_t)from.host << 16 | from.port;
    const auto it = mInfoSources.find(key);
    if (it == mInfoSources.end())
    {
        return mInfoSources.size() < 256 && mInfoSources.emplace(key, 1).second;
    }
    return it->second++ < 5;
}

void net::Listing::OnRaw(const uint8_t* data, size_t size, const RawAddress& from)
{
    const Clock::time_point now = Clock::now();
    const int type = Type(data, size);
    if (type == kAck && mPublic && from.host == mCoordinator.host && from.port == mCoordinator.port && size >= kAckSize &&
        Get32(data + 5) == mNonce)
    {
        const std::string code((const char*)data + 9, 6);
        mAcks++;
        mCodeAcks = code == mCode ? mCodeAcks + 1 : 1;
        mUnanswered = 0;
        mCookieResent = false;
        mInterval = data[16] >= 1 && data[16] <= 120 ? data[16] : 10;
        mNextHeartbeat = std::min(mNextHeartbeat, now + std::chrono::seconds(mInterval));
        // A code's first probe goes out with its first ack: until the next one, whether it came back isn't known
        const int reachable = data[15] & 1 ? 1 : mCodeAcks > 1 ? 0 : -1;
        if (code != mCode || reachable != mReachable)
        {
            mCode = code;
            mReachable = reachable;
            printf("net: coordinator: code %s, %s\n", code.c_str(),
                   reachable > 0    ? "reachable"
                   : reachable == 0 ? "not reachable from the internet"
                                    : "checking whether players can reach it");
        }
    }
    else if (type == kCookie && mPublic && from.host == mCoordinator.host && from.port == mCoordinator.port &&
             size >= kCookieSize && Get32(data + 5) == mNonce)
    {
        // A heartbeat counts only with the cookie of its source address: sent again at once, once per ack
        memcpy(mCookie, data + 9, sizeof(mCookie));
        mUnanswered = 0;
        if (!mCookieResent)
        {
            mCookieResent = true;
            mNextHeartbeat = now;
        }
    }
    else if (type == kProbe && size >= kProbeSize &&
             (mPublic && from.host == mCoordinator.host ? Allow(mCoordinatorProbes, mCoordinatorProbeSecond, 4, now)
                                                        : Allow(mProbes, mProbeSecond, 4, now)))
    {
        uint8_t reply[kProbeSize];
        memcpy(reply, data, kProbeSize);
        reply[4] = kProbeReply;
        mTransport->SendRaw(from, reply, sizeof(reply));
    }
    else if (type == kInfoRequest && size >= 9)
    {
        std::vector<uint8_t> b;
        Header(b, kInfo);
        Put32(b, Get32(data + 5));
        b.push_back((uint8_t)std::min(mInfo.players, 255));
        b.push_back((uint8_t)std::min(mInfo.max, 255));
        b.push_back(0);
        PutString(b, mInfo.name, 32);
        PutString(b, mInfo.map, 20);
        PutString(b, mInfo.build, 40);
        if (b.size() <= size && AllowInfo(from, now))
        {
            mTransport->SendRaw(from, b.data(), b.size());
        }
    }
}

std::vector<uint8_t> net::InfoRequest(uint32_t nonce)
{
    std::vector<uint8_t> b;
    Header(b, kInfoRequest);
    Put32(b, nonce);
    b.resize(kInfoRequestSize);
    return b;
}

bool net::ParseInfo(const uint8_t* data, size_t size, uint32_t* nonce, ListingInfo* info)
{
    if (Type(data, size) != kInfo || size < 12)
    {
        return false;
    }
    *nonce = Get32(data + 5);
    info->players = data[9];
    info->max = data[10];
    const uint8_t* p = data + 12;
    const uint8_t* end = data + size;
    return GetString(p, end, &info->name) && GetString(p, end, &info->map) && GetString(p, end, &info->build);
}
