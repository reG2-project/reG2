// port/net (port/docs/netcode.md, "Hosting a game"): the server the network page's "Host game" starts, as a child
// process of the game (the same program with --server), and what it says about itself.
#pragma once
#include <string>

namespace net
{
struct HostSettings
{
    std::string map; // a map's name (data/<map>.mmp), empty for every map in turn
    int players = 0;
    int bots = 0;
    std::string title;
    int gameType = 1; // --gametype: 1 frags, 2 points, 3 tag
    bool listed = true; // --public: on the server list, else private (joined by address)
    std::string password; // --password, empty for none
};

struct HostStatus
{
    bool running = false; // started and not ended yet
    // From its last "status:" line (session/server.cpp): its port (0 until it says), the router's state ("pending",
    // "open", "private", "closed", "off"), its public address as the coordinator sees it ("-" until it answers) and the
    // coordinator's word (Listing::State: "pending", "none", "checking", "reachable", "unreachable", "off")
    int port = 0;
    std::string upnp, publicAddress, coordinator;
    std::string lan; // this machine's address on its network when the server started, empty if none
    bool listed = false; // its settings'
    std::string ended; // why it ended, once it did
    bool Checked() const; // whether players can reach it from the internet is known, or can't be
};

// How players reach a hosted game, for its host (the progress page, the warmup's bottom lines): on this network, then
// from the internet by the coordinator's probe. <brief>: in the game, short of the help sentence
struct HostReach
{
    std::string lan, internet;
    bool unreachable = false; // the probe didn't get through: the port needs opening
};
HostReach GetHostReach(const HostStatus& status, bool brief);

void SetHostProgram(const char* argv0); // main()'s argv[0]: the program a host starts
// The server started; false and <error> if it couldn't be (or the last one hasn't ended yet)
bool StartHost(const HostSettings& settings, std::string* error);
HostStatus GetHostStatus();
// Its stdin closed: the server tells its players and ends (--exit-on-eof). Any number of times
void StopHost();
// This machine's address on its network (the one its route to the internet goes from), empty if it has none
std::string LanAddress();
} // namespace net
