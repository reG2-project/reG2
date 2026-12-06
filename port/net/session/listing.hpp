// port/net (port/docs/netcode.md, "Hosting a game"): a server's side of the server list. Every server answers the
// list's info query on its game socket; a public one (--public) also sends heartbeats to the coordinator from it and
// answers its probes (port/net/coordinator/README.md), and prints its join code and whether players can reach it.
#pragma once
#include "../transport/transport.hpp"
#include <chrono>
#include <memory>
#include <stdint.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace net
{
const char* const kCoordinatorHost = "37.120.165.27";
const uint16_t kCoordinatorPort = 27900; // its UDP and its HTTP

// What a server tells the list about its game
struct ListingInfo
{
    std::string name, map, build;
    int players = 0, max = 0;
    int gameType = 0; // 1 frags, 2 points, 3 tag
    bool unlisted = false; // a join code, but not on the list
};

// The coordinator's "host[:port]": GTA2_COORDINATOR, else the official one
std::string CoordinatorAddress();

class Listing
{
  public:
    // Takes <transport>'s raw datagrams; heartbeats to <coordinator> ("host[:port]") if it isn't empty, its name
    // looked up again every 30 s in the background while that fails
    void Start(Transport* transport, const std::string& coordinator);
    // The port players join at when it isn't the one the heartbeats leave from (a router's mapping), 0 if it is:
    // heartbeated at once when it changes
    void SetPublicPort(uint16_t port);
    // The port players on our LAN join at (the server's), told the coordinator with our LAN address
    void SetLanPort(uint16_t port);
    // The game's state for the next heartbeat and info answers, and the heartbeat when it is due
    void Update(const ListingInfo& info);
    // The server ends: off the list at once rather than when its heartbeats stop
    void Goodbye();
    // For the status line: the join code, "pending" until the coordinator answers, "none" if it doesn't, "off" when
    // not listed; and whether its probe got through
    std::string Code() const;
    bool Reachable() const { return mReachable > 0; }

  private:
    using Clock = std::chrono::steady_clock;
    void OnRaw(const uint8_t* data, size_t size, const RawAddress& from);
    void SendHeartbeat(Clock::time_point now);
    bool Allow(int& count, Clock::time_point& second, int max, Clock::time_point now);
    bool AllowInfo(const RawAddress& from, Clock::time_point now);
    void Found(uint32_t host);
    void LookUp(Clock::time_point now);

    Transport* mTransport = nullptr;
    ListingInfo mInfo;
    uint16_t mPublicPort = 0;
    bool mPublic = false;
    RawAddress mCoordinator; // host 0 until its name is found
    std::string mCoordinatorText, mCoordinatorHost;
    std::shared_ptr<struct CoordinatorLookup> mLookup; // the one running, shared with its thread
    Clock::time_point mNextLookup;
    uint32_t mNonce = 0;
    uint8_t mCookie[8] = {}; // the coordinator's last, echoed in every heartbeat
    bool mCookieResent = false; // a heartbeat went again at once for a new cookie, since the last ack
    Clock::time_point mNextHeartbeat;
    int mInterval = 10; // seconds, the ack's
    int mUnanswered = 0; // heartbeats since the last ack
    bool mNoAnswer = false; // said so, no ack since
    std::string mCode; // sent back in the heartbeats with its proof: kept across a coordinator restart or a new address
    uint8_t mProof[8] = {}; // the acks', for <mCode>
    uint8_t mToken[8] = {}; // the acks', proves a goodbye is ours and keys the punch-tos' MAC
    uint32_t mPunchSeq = 0; // the last punch-to's: one is taken once
    int mReachable = -1; // the last ack's, -1 before the probe could tell
    int mAcks = 0;
    int mCodeAcks = 0; // since <mCode> was given
    // Probes answered this second, from anyone: a probe may come from another IP than the coordinator's (-probe)
    int mProbes = 0;
    Clock::time_point mProbeSecond;
    std::unordered_map<uint64_t, int> mInfoSources; // info answers this second by address
    Clock::time_point mInfoSecond;
    struct PunchTarget
    {
        RawAddress to;
        Clock::time_point next, until, since;
    };
    std::vector<PunchTarget> mPunchTargets;
    uint32_t mLanHost = 0; // network order, 0: unknown
    uint16_t mLanPort = 0;
    int mPunches = 0; // punch-to messages taken this second
    Clock::time_point mPunchSecond;
};

// A heartbeat (the coordinator's README): <lan> host 0 for none, <code> empty for none
std::vector<uint8_t> HeartbeatMessage(uint32_t nonce, uint16_t publicPort, const ListingInfo& info, const uint8_t cookie[8],
                                      const RawAddress& lan, const std::string& code, const uint8_t proof[8]);
// The server list's info query and its answer: the request is padded, so the answer is never larger
std::vector<uint8_t> InfoRequest(uint32_t nonce);
std::vector<uint8_t> InfoMessage(uint32_t nonce, const ListingInfo& info);
bool ParseInfo(const uint8_t* data, size_t size, uint32_t* nonce, ListingInfo* info);
} // namespace net
