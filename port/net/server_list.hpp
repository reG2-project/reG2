// port/net (port/docs/netcode.md, "Playing"): the network page's server list and join codes. The coordinator's HTTP
// API (port/net/coordinator/README.md) is read in the background with curl or wget, as the update check does
// (port/src/options_menu.cpp), and the servers listed with an address answer an info query: their ping.
#pragma once
#include <string>
#include <vector>

namespace net
{
struct ListedGame
{
    std::string name, map, version, code, address, region;
    int players = 0, max = 0;
    bool reachable = false; // the coordinator's probe got through: <address> is joined directly
    bool sameBuild = false; // its version is this build's
    int pingMs = -1; // the info query's round trip, -1 until it is answered
};

enum FetchState
{
    kFetching,
    kFetched,
    kNotFound, // the coordinator answered, with no such game (a code)
    kUnreachable, // no answer from the coordinator
};

void FetchServerList(); // GET /servers, then the info queries
FetchState ServerListState();
const std::vector<ListedGame>& ServerList(); // as of the last PollServerList
void PollServerList(); // each frame the list shows: the fetch's result and the info answers

bool IsJoinCode(const std::string& text); // six characters of the coordinator's code alphabet
void LookUpCode(const std::string& code); // GET /code/<code>
FetchState CodeState(ListedGame* game); // <game> once kFetched
} // namespace net
