// port/net (port/docs/netcode.md, "Running"): the netcode's command line, see cmdline.cpp.
#pragma once
#include "session/client.hpp"
#include "session/server.hpp"
#include <stdint.h>
#include <string>
#include <vector>

namespace net
{
struct NetOptions
{
    bool server = false; // --server
    bool window = false; // --window: a server shown in a window (else headless)
    bool crashed = false; // --crashed: a network game's crash started the game again (port_RelaunchOnCrash)
    bool exitOnEof = false; // --exit-on-eof: a server that ends when its stdin closes (the game's host page)
    bool upnp = false; // --upnp: a server that opens its port on the router (upnp.cpp)
    std::string connect; // --connect host[:port]
    std::string replay; // --replay <file>
    std::string map; // --map
    std::string maps; // --maps <mmp>,<mmp>,...
    std::string rounds; // --rounds on|off (default: on, off with --arena)
    bool bots = false; // --bots N: the arena's bots for people, with the round flow
    int minPlayers = -1; // --minplayers N (default: 2, 1 with bots on the server)
    int traffic = 16; // --traffic
    ServerConfig sc;
    ClientConfig cc;
};

// Takes the netcode's options out of <args>, the rest stays for the game; false: an error, printed (a server's option
// without --server too). Without --server, --connect or --replay, only --name and the link conditioner's apply: to a
// join from the frontend's network page
bool ParseOptions(std::vector<std::string>& args, NetOptions& o);
// "host[:port]" into <host>, and <port> when it has one
void ParseAddress(const std::string& address, std::string* host, uint16_t* port);
void PrintUsage(); // --help
std::vector<std::string> SplitCommas(const std::string& list); // "a,b,c"
} // namespace net
