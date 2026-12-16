// port/net (port/docs/netcode.md, "Hosting a game"): see listing.hpp. The wire format is the coordinator's README's.
#include "listing.hpp"
#include "coordinator_wire.hpp"
#include "../cmdline.hpp"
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
const int kCheckS = 3; // a heartbeat this soon after a probe's ack: the next ack tells whether the probe came through
} // namespace

std::string net::CoordinatorUrl()
{
    const char* env = getenv("GTA2_COORDINATOR");
    const std::string url = env && *env ? env : kCoordinatorUrl;
    return url == "off" ? "" : url.find("://") == std::string::npos ? "http://" + url : url;
}

void net::ParseCoordinatorUrl(const std::string& url, std::string* host, uint16_t* port)
{
    const size_t scheme = url.find("://");
    const size_t at = scheme == std::string::npos ? 0 : scheme + 3;
    *port = kCoordinatorPort;
    ParseAddress(url.substr(at, url.find('/', at) - at), host, port);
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
    mOn = !coordinator.empty();
    if (mOn)
    {
        uint16_t port = 0;
        ParseCoordinatorUrl(coordinator, &mCoordinatorHost, &port);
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
    if (mOn && !mCoordinator.host)
    {
        LookUp(now);
    }
    else if (mOn && now >= mNextHeartbeat)
    {
        SendHeartbeat(now);
    }
}

const char* net::Listing::State() const
{
    return !mOn ? "off" : mNoAnswer ? "none" : !mAcks ? "pending" : mReachable > 0 ? "reachable" : mReachable == 0 ? "unreachable" : "checking";
}

std::string net::Listing::PublicAddress() const
{
    if (!mAcks)
    {
        return "";
    }
    const uint8_t* ip = (const uint8_t*)&mAddress.host;
    return std::to_string(ip[0]) + "." + std::to_string(ip[1]) + "." + std::to_string(ip[2]) + "." + std::to_string(ip[3]) + ":" +
           std::to_string(mAddress.port);
}

void net::Listing::Goodbye()
{
    if (!mOn || !mAcks)
    {
        return;
    }
    std::vector<uint8_t> b;
    Header(b, kGoodbye);
    PutBytes(b, mToken, sizeof(mToken));
    mTransport->SendRaw(mCoordinator, b.data(), b.size());
}

void net::Listing::SetPublicPort(uint16_t port)
{
    if (port != mPublicPort)
    {
        mPublicPort = port;
        mNextHeartbeat = Clock::now();
        mReachable = mAcks ? -1 : mReachable; // the coordinator probes the new port: unknown until its acks tell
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
    const std::vector<uint8_t> b = HeartbeatMessage(mNonce, mPublicPort, mInfo, mCookie);
    mTransport->SendRaw(mCoordinator, b.data(), b.size());
    mUnanswered++;
    mNextHeartbeat = now + std::chrono::seconds(mAcks == 0 && mUnanswered == 1 ? kNoAnswerS : mInterval);
}

// A few a second per source (a list asks a second apart), and the sources tracked each second bounded
bool net::Listing::Allow(Budget& budget, uint64_t source, int max, Clock::time_point now)
{
    if (now - budget.second >= std::chrono::seconds(1))
    {
        budget.second = now;
        budget.sources.clear();
    }
    const auto it = budget.sources.find(source);
    if (it == budget.sources.end())
    {
        return budget.sources.size() < 256 && budget.sources.emplace(source, 1).second;
    }
    return it->second++ < max;
}

void net::Listing::OnRaw(const uint8_t* data, size_t size, const RawAddress& from)
{
    const Clock::time_point now = Clock::now();
    const int type = Type(data, size);
    const bool coordinator = mOn && from.host == mCoordinator.host && from.port == mCoordinator.port;
    Ack ack;
    uint32_t nonce;
    uint8_t cookie[8];
    if (coordinator && ParseAck(data, size, &ack) && ack.nonce == mNonce)
    {
        memcpy(mToken, ack.token, sizeof(mToken));
        mAddressAcks = ack.address.host == mAddress.host && ack.address.port == mAddress.port ? mAddressAcks + 1 : 1;
        mAddress = ack.address;
        mAcks++;
        mNoAnswer = false;
        mUnanswered = 0;
        mCookieResent = false;
        mInterval = ack.interval >= 1 && ack.interval <= 120 ? ack.interval : 10;
        // A new address's probe goes out with its first ack: the next ack, soon after, tells whether it came back
        const int reachable = ack.reachable ? 1 : mAddressAcks > 1 ? 0 : -1;
        mNextHeartbeat = std::min(mNextHeartbeat, now + std::chrono::seconds(reachable < 0 ? kCheckS : mInterval));
        if (reachable != mReachable)
        {
            mReachable = reachable;
            const std::string at = PublicAddress();
            if (reachable > 0)
            {
                printf("net: coordinator: reachable from the internet at %s, %s\n", at.c_str(), ack.listed ? "listed" : "not listed");
            }
            else if (reachable == 0)
            {
                printf("net: coordinator: not reachable from the internet at %s: open UDP port %u on the router\n", at.c_str(),
                       (unsigned)mAddress.port);
            }
            else
            {
                printf("net: coordinator: checking whether players can reach %s\n", at.c_str());
            }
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
    else if (type == kProbe && size >= kProbeSize &&
             ((mOn && from.host == mCoordinator.host) || Allow(mProbes, from.host, 4, now))) // its IP at any port (--probe)
    {
        uint8_t reply[kProbeSize];
        memcpy(reply, data, kProbeSize);
        reply[4] = kProbeReply;
        mTransport->SendRaw(from, reply, sizeof(reply));
    }
    else if (type == kInfoRequest && size >= 9)
    {
        const std::vector<uint8_t> b = InfoMessage(Get32(data + 5), mInfo);
        if (b.size() <= size && Allow(mInfos, (uint64_t)from.host << 16 | from.port, 5, now))
        {
            mTransport->SendRaw(from, b.data(), b.size());
        }
    }
}

std::vector<uint8_t> net::HeartbeatMessage(uint32_t nonce, uint16_t publicPort, const ListingInfo& info, const uint8_t cookie[8])
{
    std::vector<uint8_t> b;
    Header(b, kHeartbeat);
    b.push_back(kVersion);
    Put32(b, nonce);
    Put16(b, publicPort);
    b.push_back((uint8_t)std::min(info.players, 255));
    b.push_back((uint8_t)std::min(info.max, 255));
    b.push_back((uint8_t)((info.password ? kFlagPassword : 0) | (info.hidden ? kFlagPrivate : 0) | (info.gameType & 3) << 2));
    PutString(b, info.name, 32);
    PutString(b, info.map, 20);
    PutString(b, info.build, 40);
    PutBytes(b, cookie, 8);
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
    b.push_back(info.password ? kFlagPassword : 0);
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
    info->password = (data[11] & kFlagPassword) != 0;
    const uint8_t* p = data + 12;
    const uint8_t* end = data + size;
    return GetString(p, end, &info->name) && GetString(p, end, &info->map) && GetString(p, end, &info->build);
}
