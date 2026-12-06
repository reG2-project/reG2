// port/net (port/docs/netcode.md, "Playing"): the coordinator's JSON answers (port/net/coordinator/README.md,
// "HTTP API"), a game or the list of them, read into the server list's games.
#pragma once
#include <string>
#include <vector>

namespace net
{
struct ListedGame
{
    std::string name, map, version, code, address, region, mode; // mode: frags, points, tag or empty
    int players = 0, max = 0;
    bool reachable = false; // the coordinator's probe got through: <address> is joined directly
    bool sameBuild = false; // its version is this build's
    int pingMs = -1; // the info query's round trip, -1 until it is answered
};

// GET /code/<code>'s object; false if it isn't one
bool ParseListedGame(const std::string& body, ListedGame* game);
// GET /servers' array of them; false if it isn't one
bool ParseListedGames(const std::string& body, std::vector<ListedGame>* games);
} // namespace net
