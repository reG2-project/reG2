// port/net (port/docs/netcode.md, "Playing"): the network page's server list. The coordinator's HTTP API
// (port/net/coordinator/README.md) is read in the background with naett, and the servers listed answer an info
// query: their ping.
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
    kUnreachable, // no answer from the coordinator
};

void FetchServerList(); // GET /servers, then the info queries
FetchState ServerListState();
const std::vector<ListedGame>& ServerList(); // as of the last PollServerList
void PollServerList(); // each frame the list shows: the fetch's result and the info answers
} // namespace net
