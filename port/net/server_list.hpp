// port/net (port/docs/netcode.md, "Playing"): the network page's server list and join codes. The coordinator's HTTP
// API (port/net/coordinator/README.md) is read in the background over HTTP/1.0, and the servers listed with an address
// answer an info query: their ping.
#pragma once
#include "core/list_json.hpp"
#include <string>
#include <vector>

namespace net
{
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
void LookUpCode(const std::string& code); // GET /code/<code>, else the code as a machine's name
// <game> once kFetched; else <machine>, the address of a machine of the code's name, empty if none
FetchState CodeState(ListedGame* game, std::string* machine);
} // namespace net
