// A map's data beyond what the game handles (port/docs/netcode.md, "Map check"): logged once a kind in single player;
// a network game's hook ends the map, and true tells the watchdog to stop the thread
#pragma once

bool port_MapDataError(const char* what);
extern void (*gPortMapErrorHook)(const char* what);
