// A map's data beyond what the game handles: a port-only bound fired, a script slot read as another type, a script
// thread past its command budget (port/docs/netcode.md, "Map check"). Single player: one log line a kind, the game
// goes on. A network game sets gPortMapErrorHook and ends that map; true then (the watchdog stops the thread)
#pragma once

bool port_MapDataError(const char* what);
extern void (*gPortMapErrorHook)(const char* what);
