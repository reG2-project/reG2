// port/net (port/docs/netcode.md, "Hosting a game"): see listing.hpp. The wire format is the coordinator's README's.
#include "listing.hpp"
#include "coordinator_wire.hpp"
#include "../cmdline.hpp"
#include "../core/hmac_sha256.hpp"
#include <algorithm>
#include <atomic>
#include <enet/enet.h>
#include <random>
#include <system_error>
#include <thread>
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

std::string net::CoordinatorAddress()
{
    const char* env = getenv("GTA2_COORDINATOR");
    return env && *env ? env : kCoordinatorHost;
}

namespace net
{
struct CoordinatorLookup
{
    std::string host;
    std::atomic<bool> done{false};
    uint32_t address = 0; // set before <done>, 0 if not found
};
} // namespace net

namespace
{
const int kLookupEveryS = 30;

uint32_t Resolve(const std::string& host)
{
    ENetAddress address;
    return enet_address_set_host(&address, host.c_str()) == 0 ? address.host : 0;
}

void RunLookup(std::shared_ptr<net::CoordinatorLookup> lookup)
{
    lookup->address = Resolve(lookup->host);
    lookup->done = true;
}
} // namespace

void net::Listing::Start(Transport* transport, const std::string& coordinator)
{
    mTransport = transport;
    mPublic = !coordinator.empty();
    if (mPublic)
    {
        uint16_t port = kCoordinatorPort;
        ParseAddress(coordinator, &mCoordinatorHost, &port);
        mCoordinator.port = port;
        mCoordinatorText = mCoordinatorHost + ":" + std::to_string(port);
        mNonce = std::random_device()();
        if (const uint32_t host = Resolve(mCoordinatorHost))
        {
            Found(host);
        }
        else
        {
            printf("net: coordinator: can't look up %s, trying again every %d s\n", mCoordinatorHost.c_str(), kLookupEveryS);
            mNoAnswer = true;
            mNextLookup = Clock::now() + std::chrono::seconds(kLookupEveryS);
        }
    }
    mTransport->SetRawHandler([this](const uint8_t* data, size_t size, const RawAddress& from) { OnRaw(data, size, from); });
}

void net::Listing::Found(uint32_t host)
{
    mCoordinator.host = host;
    mNoAnswer = false;
    mLanHost = LocalAddressToward(mCoordinator);
    mNextHeartbeat = Clock::now();
}

void net::Listing::LookUp(Clock::time_point now)
{
    if (mLookup && mLookup->done)
    {
        if (mLookup->address)
        {
            printf("net: coordinator: %s found\n", mCoordinatorHost.c_str());
            Found(mLookup->address);
        }
        mLookup.reset();
    }
    else if (!mLookup && now >= mNextLookup)
    {
        mNextLookup = now + std::chrono::seconds(kLookupEveryS);
        mLookup = std::make_shared<CoordinatorLookup>();
        mLookup->host = mCoordinatorHost;
        try
        {
            std::thread(RunLookup, mLookup).detach();
        }
        catch (const std::system_error&)
        {
            RunLookup(mLookup);
        }
    }
}

void net::Listing::Update(const ListingInfo& info)
{
    mInfo = info;
    const Clock::time_point now = Clock::now();
    if (mPublic && !mCoordinator.host)
    {
        LookUp(now);
    }
    else if (mPublic && now >= mNextHeartbeat)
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

std::string net::Listing::Code() const
{
    return !mPublic ? "off" : !mCode.empty() ? mCode : mNoAnswer ? "none" : "pending";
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
        mNoAnswer = true;
        mReachable = -2; // its next ack is said again
    }
    const uint32_t lan = LocalAddressToward(mCoordinator); // a new DHCP lease or network: the trailer follows it
    if (lan != mLanHost)
    {
        printf("net: coordinator: our LAN address changed\n");
        mLanHost = lan;
    }
    const std::vector<uint8_t> b = HeartbeatMessage(mNonce, mPublicPort, mInfo, mCookie, RawAddress{mLanHost, mLanPort}, mCode, mProof);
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
    const bool coordinator = mPublic && from.host == mCoordinator.host && from.port == mCoordinator.port;
    Ack ack;
    uint32_t nonce;
    uint8_t cookie[8];
    std::vector<RawAddress> punchTo;
    uint32_t seq;
    if (coordinator && ParseAck(data, size, &ack) && ack.nonce == mNonce)
    {
        const std::string& code = ack.code;
        if (memcmp(mToken, ack.token, sizeof(mToken)) != 0)
        {
            memcpy(mToken, ack.token, sizeof(mToken));
            mPunchSeq = 0; // a new listing's punch-tos count from 1
        }
        memcpy(mProof, ack.proof, sizeof(mProof));
        mAcks++;
        mNoAnswer = false;
        mCodeAcks = code == mCode ? mCodeAcks + 1 : 1;
        mUnanswered = 0;
        mCookieResent = false;
        mInterval = ack.interval >= 1 && ack.interval <= 120 ? ack.interval : 10;
        mNextHeartbeat = std::min(mNextHeartbeat, now + std::chrono::seconds(mInterval));
        // A code's first probe goes out with its first ack: until the next one, whether it came back isn't known
        const int reachable = ack.reachable ? 1 : mCodeAcks > 1 ? 0 : -1;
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
    else if (coordinator && ParseCookie(data, size, &nonce, cookie) && nonce == mNonce)
    {
        // A heartbeat counts only with the cookie of its source address: sent again at once, once per ack, unless
        // acked already (the next cookie, sent before ours runs out)
        memcpy(mCookie, cookie, sizeof(mCookie));
        const bool acked = mUnanswered == 0;
        mUnanswered = 0;
        if (!acked && !mCookieResent)
        {
            mCookieResent = true;
            mNextHeartbeat = now;
        }
    }
    else if (type == kProbe && size >= kProbeSize && Allow(mProbes, mProbeSecond, 4, now))
    {
        uint8_t reply[kProbeSize];
        memcpy(reply, data, kProbeSize);
        reply[4] = kProbeReply;
        mTransport->SendRaw(from, reply, sizeof(reply));
    }
    else if (coordinator && mAcks && ParsePunchTo(data, size, mToken, mPunchSeq, &punchTo, &seq))
    {
        mPunchSeq = seq;
        if (!Allow(mPunches, mPunchSecond, 8, now))
        {
            return;
        }
        // The joiner's address, then its LAN addresses when it is behind our router
        for (const RawAddress& to : punchTo)
        {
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
        const std::vector<uint8_t> b = InfoMessage(Get32(data + 5), mInfo);
        if (b.size() <= size && AllowInfo(from, now))
        {
            mTransport->SendRaw(from, b.data(), b.size());
        }
    }
}

std::vector<uint8_t> net::HeartbeatMessage(uint32_t nonce, uint16_t publicPort, const ListingInfo& info, const uint8_t cookie[8],
                                           const RawAddress& lan, const std::string& code, const uint8_t proof[8])
{
    std::vector<uint8_t> b;
    Header(b, kHeartbeat);
    b.push_back(kVersion);
    Put32(b, nonce);
    Put16(b, publicPort);
    b.push_back((uint8_t)std::min(info.players, 255));
    b.push_back((uint8_t)std::min(info.max, 255));
    b.push_back((uint8_t)((info.unlisted ? 2 : 0) | (info.gameType & 3) << 2));
    PutString(b, info.name, 32);
    PutString(b, info.map, 20);
    PutString(b, info.build, 40);
    PutBytes(b, cookie, 8);
    const bool any = IsPrivate(lan.host) && lan.port;
    b.push_back(any); // our LAN addresses, for players behind our router (the coordinator's README, "Hole punching")
    if (any)
    {
        PutAddress(b, lan);
    }
    if (!code.empty())
    {
        PutBytes(b, code.data(), code.size());
        PutBytes(b, proof, 8);
    }
    b.resize(std::max(b.size(), kAckSize)); // the coordinator answers no more bytes than it gets
    return b;
}

std::vector<uint8_t> net::InfoMessage(uint32_t nonce, const ListingInfo& info)
{
    std::vector<uint8_t> b;
    Header(b, kInfo);
    Put32(b, nonce);
    b.push_back((uint8_t)std::min(info.players, 255));
    b.push_back((uint8_t)std::min(info.max, 255));
    b.push_back(0);
    PutString(b, info.name, 32);
    PutString(b, info.map, 20);
    PutString(b, info.build, 40);
    return b;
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
