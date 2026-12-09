// port/net: the netcode's command line (net_main.cpp), called by port/compat/src/main.cpp before the game starts.
#pragma once
#include <string>
#include <vector>

// Takes the netcode's options out of <args>. 0: no network game; 1: start the network game (the caller adds the
// game's -N); -1: an error, already printed. <program>: argv[0], what the network page's "Host game" starts
int NetMain_Init(const char* program, std::vector<std::string>& args);
void NetMain_PrintUsage(); // --help: the command line

// The frontend's network page (port/net/menu.cpp): a join in the background. NetMenu_Poll each frame: 1 welcomed (the
// network game is set up: the frontend boots it), 0 not yet, -1 failed (<error> says why)
bool NetMenu_Join(const std::string& address, const std::string& name, std::string* error);
// The same for a join code's server that the coordinator can't reach: through it, by hole punching
bool NetMenu_JoinCode(const std::string& code, const std::string& name, std::string* error);
int NetMenu_Poll(std::string* error);
void NetMenu_Cancel();
const std::string& NetMenu_DefaultName(); // --name, if the command line gave one
void NetMenu_Install(); // the page's hooks in the frontend (port/net/menu.cpp)
int NetMenu_Page(); // its frontend page
bool NetMenu_Typing(); // a field typed into
void NetMenu_SetStatus(const std::string& status); // the line under its options
// The joined game's code for its players to invite with (NetMenu_Join's); <host>: our host page's server, whose code
// and router's state come from it as they change
void NetMenu_SetInvite(const std::string& code, bool host);
int NetMenu_JoinStep(); // while joining: 0 reaching the server, 1 connected and waiting for its welcome
