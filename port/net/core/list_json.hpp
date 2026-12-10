// port/net (port/docs/netcode.md, "Playing"): the coordinator's JSON answers (port/net/coordinator/README.md,
// "HTTP API"), a game or the list of them, read into the server list's games.
#pragma once
#include <string>
#include <vector>

namespace net
{
struct ListedGame
{
    std::string name, map, version, address, mode; // mode: frags, points, tag or empty
    int players = 0, max = 0;
    bool password = false; // it asks for one
    bool sameBuild = false; // its version is this build's
    int pingMs = -1; // the info query's round trip, -1 until it is answered
};

// GET /servers' array of games; false if it isn't one
bool ParseListedGames(const std::string& body, std::vector<ListedGame>* games);
} // namespace net
