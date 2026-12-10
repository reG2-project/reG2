// port/net (port/docs/netcode.md, "Hosting a game"): a server's side of the server list. Every server answers the
// list's info query on its game socket, sends heartbeats to the coordinator from it and answers its probes
// (port/net/coordinator/README.md), and prints whether players can reach it; a public one (--public) is listed.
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
    bool hidden = false; // private: not on the list
    bool password = false;
};

// The coordinator's "host[:port]": GTA2_COORDINATOR, else the official one; empty for GTA2_COORDINATOR=off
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
    // The game's state for the next heartbeat and info answers, and the heartbeat when it is due
    void Update(const ListingInfo& info);
    // The server ends: off the list at once rather than when its heartbeats stop
    void Goodbye();
    // For the status line: "off" without a coordinator, "pending" until it answers, "none" if it doesn't, then
    // "checking", "reachable" or "unreachable" by its probe
    const char* State() const;
    // Our address as the coordinator sees it ("ip:port", the port players join at), empty until it answers
    std::string PublicAddress() const;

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
    bool mOn = false; // a coordinator to heartbeat to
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
    uint8_t mToken[8] = {}; // the acks', proves a goodbye is ours
    RawAddress mAddress; // the last ack's
    int mReachable = -1; // the last ack's, -1 before the probe could tell
    int mAcks = 0;
    int mAddressAcks = 0; // since <mAddress> changed, which the coordinator probes at once
    // Probes answered this second, from anyone: a probe may come from another IP than the coordinator's (-probe)
    int mProbes = 0;
    Clock::time_point mProbeSecond;
    std::unordered_map<uint64_t, int> mInfoSources; // info answers this second by address
    Clock::time_point mInfoSecond;
};

// A heartbeat (the coordinator's README)
std::vector<uint8_t> HeartbeatMessage(uint32_t nonce, uint16_t publicPort, const ListingInfo& info, const uint8_t cookie[8]);
// The server list's info query and its answer: the request is padded, so the answer is never larger
std::vector<uint8_t> InfoRequest(uint32_t nonce);
std::vector<uint8_t> InfoMessage(uint32_t nonce, const ListingInfo& info);
bool ParseInfo(const uint8_t* data, size_t size, uint32_t* nonce, ListingInfo* info);
} // namespace net
