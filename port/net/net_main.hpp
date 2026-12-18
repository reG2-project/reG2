// port/net: the netcode's command line (net_main.cpp), called by port/compat/src/main.cpp before the game starts.
#pragma once
#include <stdint.h>
#include <string>
#include <vector>

// Takes the netcode's options out of <args>. 0: no network game; 1: start the network game (the caller adds the
// game's -N); -1: an error, already printed. <program>: argv[0], what the network page's "Host game" starts
int NetMain_Init(const char* program, std::vector<std::string>& args);
void NetMain_PrintUsage(); // --help: the command line

// The frontend's network page (port/net/menu.cpp): a join in the background. NetMenu_Poll each frame: 1 welcomed (the
// network game is set up: the frontend boots it), 0 not yet, -1 failed (<error> says why)
bool NetMenu_Join(const std::string& address, const std::string& password, const std::string& name, std::string* error);
int NetMenu_Poll(std::string* error);
int NetMenu_RejectKind(); // after NetMenu_Poll's -1: the server's refusal (net::Reject::Kind), 0 for any other failure
void NetMenu_Cancel();
const std::string& NetMenu_DefaultName(); // --name, if the command line gave one
void NetMenu_Install(); // the page's hooks in the frontend (port/net/menu.cpp)
int NetMenu_Page(); // its frontend page
bool NetMenu_Typing(); // a field typed into
void NetMenu_SetStatus(const std::string& status); // the line under its options
// The game joined is our host page's server: the warmup shows how players reach it, as it changes
void NetMenu_SetHost(bool host);
int NetMenu_JoinStep(); // while joining: 0 reaching the server, 1 connected and waiting for its welcome, 2 downloading its map
// While downloading: the map's title, its bytes so far and in all, and whether its check runs
void NetMenu_JoinDownload(std::string* title, uint64_t* have, uint64_t* total, bool* checking);
// A game left to download its next map (Client::RejoinForMap): the join page, its join under way (<error>: it failed)
void NetMenu_Rejoining(const std::string& address, const std::string& error);
