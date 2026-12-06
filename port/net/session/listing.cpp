// port/net (port/docs/netcode.md, "Hosting a game"): see listing.hpp. The wire format is the coordinator's README's.
#include "listing.hpp"
#include "coordinator_wire.hpp"
#include "../cmdline.hpp"
#include "../core/hmac_sha256.hpp"
#include <algorithm>
#include <enet/enet.h>
#include <random>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace
{
using namespace net::wire;
const int kNoAnswerS = 3; // no ack this long after the first heartbeat: said once, the heartbeats go on
const int kPunchEveryMs = 150, kPunchForMs = 3000; // a joiner's punches, renewed by each of its requests
const size_t kPunchTargets = 16;
const int kPunchTargetsPerIP = 2;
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
        mLanHost = LocalAddressToward(mCoordinator);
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
    // To a joiner its router keeps out: sending to it opens ours to its answers, again and again over a few seconds
    // as a punch can be lost and a router can be slow to map
    std::vector<uint8_t> punch;
    Header(punch, kPunch);
    for (size_t i = 0; i < mPunchTargets.size();)
    {
        PunchTarget& t = mPunchTargets[i];
        if (now >= t.until)
        {
            mPunchTargets.erase(mPunchTargets.begin() + i);
            continue;
        }
        if (now >= t.next)
        {
            mTransport->SendRaw(t.to, punch.data(), punch.size());
            t.next = now + std::chrono::milliseconds(kPunchEveryMs);
        }
        i++;
    }
}

void net::Listing::Goodbye()
{
    if (!mPublic || !mAcks)
    {
        return;
    }
    std::vector<uint8_t> b;
    Header(b, kGoodbye);
    PutBytes(b, mToken, sizeof(mToken));
    mTransport->SendRaw(mCoordinator, b.data(), b.size());
}

void net::Listing::SetLanPort(uint16_t port)
{
    mLanPort = port;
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
        mReachable = -2; // its next ack is said again
    }
    std::vector<uint8_t> b;
    Header(b, kHeartbeat);
    b.push_back(kVersion);
    Put32(b, mNonce);
    Put16(b, mPublicPort);
    b.push_back((uint8_t)std::min(mInfo.players, 255));
    b.push_back((uint8_t)std::min(mInfo.max, 255));
    b.push_back((uint8_t)((mInfo.unlisted ? 2 : 0) | (mInfo.gameType & 3) << 2)); // the coordinator's README
    PutString(b, mInfo.name, 32);
    PutString(b, mInfo.map, 20);
    PutString(b, mInfo.build, 40);
    PutBytes(b, mCookie, sizeof(mCookie));
    const bool lan = IsPrivate(mLanHost) && mLanPort;
    b.push_back(lan); // our LAN addresses, for players behind our router (the coordinator's README, "Hole punching")
    if (lan)
    {
        PutAddress(b, RawAddress{mLanHost, mLanPort});
    }
    if (!mCode.empty())
    {
        PutBytes(b, mCode.data(), mCode.size());
        PutBytes(b, mProof, sizeof(mProof));
    }
    b.resize(std::max(b.size(), kAckSize)); // the coordinator answers no more bytes than it gets
    mTransport->SendRaw(mCoordinator, b.data(), b.size());
    mUnanswered++;
    mNextHeartbeat = now + std::chrono::seconds(mAcks == 0 && mUnanswered == 1 ? kNoAnswerS : mInterval);
}

// The coordinator's, keyed by the token of our listing (an address can be spoofed), and newer than the last taken
bool net::Listing::PunchToValid(const uint8_t* data, size_t size)
{
    if (size < 12 || !mAcks)
    {
        return false;
    }
    const size_t seqAt = 12 + 6 * (size_t)data[11];
    uint8_t mac[32];
    if (data[11] > kLanMax || size < seqAt + 4 + 8)
    {
        return false;
    }
    HmacSha256(mToken, sizeof(mToken), data, seqAt + 4, mac);
    const uint32_t seq = Get32(data + seqAt);
    if (memcmp(mac, data + seqAt + 4, 8) != 0 || seq <= mPunchSeq)
    {
        return false;
    }
    mPunchSeq = seq;
    return true;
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
        Get32(data + 5) == mNonce && ValidCode(data + 9))
    {
        const std::string code((const char*)data + 9, 6);
        if (memcmp(mToken, data + 17, sizeof(mToken)) != 0)
        {
            memcpy(mToken, data + 17, sizeof(mToken));
            mPunchSeq = 0; // a new listing's punch-tos count from 1
        }
        memcpy(mProof, data + 25, sizeof(mProof));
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
        // A heartbeat counts only with the cookie of its source address: sent again at once, once per ack, unless
        // acked already (the next cookie, sent before ours runs out)
        memcpy(mCookie, data + 9, sizeof(mCookie));
        const bool acked = mUnanswered == 0;
        mUnanswered = 0;
        if (!acked && !mCookieResent)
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
    else if (type == kPunchTo && mPublic && from.host == mCoordinator.host && from.port == mCoordinator.port && PunchToValid(data, size) &&
             Allow(mPunches, mPunchSecond, 8, now))
    {
        // The joiner's address, then its LAN addresses when it is behind our router
        const size_t lan = LanCount(data + 11, data + size, kLanMax);
        for (size_t i = 0; i <= lan; i++)
        {
            const RawAddress to = GetAddress(i == 0 ? data + 5 : data + 12 + 6 * (i - 1));
            if (i > 0 && !IsPrivate(to.host))
            {
                continue;
            }
            auto t = std::find_if(mPunchTargets.begin(), mPunchTargets.end(),
                                  [&](const PunchTarget& p) { return p.to.host == to.host && p.to.port == to.port; });
            // A few ports per IP (two players of one house), so that one IP can't take every target: its oldest goes
            auto oldest = mPunchTargets.end();
            int sameIP = 0;
            for (auto p = mPunchTargets.begin(); p != mPunchTargets.end(); ++p)
            {
                if (p->to.host == to.host && (sameIP++, oldest == mPunchTargets.end() || p->since < oldest->since))
                {
                    oldest = p;
                }
            }
            if (t == mPunchTargets.end() && sameIP >= kPunchTargetsPerIP)
            {
                *oldest = PunchTarget{to, now, now, now};
                t = oldest;
            }
            else if (t == mPunchTargets.end() && mPunchTargets.size() < kPunchTargets)
            {
                mPunchTargets.push_back(PunchTarget{to, now, now, now});
                t = mPunchTargets.end() - 1;
            }
            if (t != mPunchTargets.end())
            {
                t->next = now;
                t->until = now + std::chrono::milliseconds(kPunchForMs);
            }
        }
        Update(mInfo); // the first punch at once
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
