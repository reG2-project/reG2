// port/net (port/docs/netcode.md, "Hosting a game"): a server's UDP port opened on the router by UPnP (miniupnpc).
#pragma once
#include <stdint.h>

namespace net
{
// Off the calling thread: finds the router, maps a public port to this machine's <port> with a lease it renews, and
// prints one line, "net: upnp: <public address>:<public port>" or "net: upnp: <why not>"
void StartUpnp(uint16_t port);
// The router's port mapped to this machine's, 0 until it is (or without UPnP)
uint16_t UpnpPort();
// The mapping removed; waits for the router's answer in progress (a request's few seconds), not for the discovery,
// which ends alone. Any number of times
void StopUpnp();
} // namespace net
