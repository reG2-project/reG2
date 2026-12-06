// port/net (port/docs/netcode.md, "Hosting a game"): see upnp.hpp.
#include "upnp.hpp"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>

#if defined(__EMSCRIPTEN__)
void net::StartUpnp(uint16_t) {}
void net::StopUpnp() {}
uint16_t net::UpnpPort()
{
    return 0;
}
#else
#include "miniupnpc.h"
#include "upnpcommands.h"
#include "upnperrors.h"

namespace
{
const int kLeaseS = 3600;
const int kCheckS = 60;
const int kOnlyPermanentLeases = 725; // the router's error for a lease other than 0
const int kConflict = 718, kActionFailed = 501, kAttempts = 16;
// The thread's phase: a stop during the discovery leaves it to end alone, as no mapping exists yet
enum
{
    kDiscovering,
    kFound,
    kAbandoned,
};
SDL_Thread* gThread;
SDL_AtomicInt* gPhase; // the thread's; freed by the thread once abandoned
SDL_Semaphore* gStop;
uint16_t gPort;
SDL_AtomicInt gMapped; // UpnpPort's

// StopUpnp called, the semaphore left signalled for the renewal loop
bool Stopping()
{
    if (!SDL_TryWaitSemaphore(gStop))
    {
        return false;
    }
    SDL_SignalSemaphore(gStop);
    return true;
}

int SDLCALL Run(void* phase)
{
    int error = 0;
    UPNPDev* devices = upnpDiscover(2000, NULL, NULL, UPNP_LOCAL_PORT_ANY, 0, 2, &error);
    UPNPUrls urls = {};
    IGDdatas data = {};
    char lan[64] = "", wan[64] = "";
    const int igd = devices ? UPNP_GetValidIGD(devices, &urls, &data, lan, sizeof(lan), wan, sizeof(wan)) : UPNP_NO_IGD;
    freeUPNPDevlist(devices);
    if (!SDL_CompareAndSwapAtomicInt((SDL_AtomicInt*)phase, kDiscovering, kFound))
    {
        if (igd != UPNP_NO_IGD)
        {
            FreeUPNPUrls(&urls);
        }
        delete (SDL_AtomicInt*)phase;
        return 0;
    }
    const std::string port = std::to_string(gPort);
    std::string external = port, lease = std::to_string(kLeaseS);
    auto add = [&] { return UPNP_AddPortMapping(urls.controlURL, data.first.servicetype, external.c_str(), port.c_str(), lan, "reG2", "UDP", NULL, lease.c_str()); };
    bool mapped = false;
    if (igd != UPNP_CONNECTED_IGD && igd != UPNP_PRIVATEIP_IGD)
    {
        printf("net: upnp: %s\n", igd == UPNP_DISCONNECTED_IGD ? "the router isn't connected to the internet" : "no UPnP router found");
    }
    else if (Stopping())
    {
        // Stopped during the discovery: nothing to map
    }
    else
    {
        // IGDv2 routers pick a free external port themselves (AddAnyPortMapping). On IGDv1, a port taken (718, or
        // 501 on some routers) is retried at random ports, as libtorrent does
        int first = 0;
        if (SDL_strstr(data.first.servicetype, "WANIPConnection:2"))
        {
            char reserved[6] = "";
            first = UPNP_AddAnyPortMapping(urls.controlURL, data.first.servicetype, port.c_str(), port.c_str(), lan, "reG2", "UDP", NULL, lease.c_str(), reserved);
            mapped = first == UPNPCOMMAND_SUCCESS && reserved[0];
            external = mapped ? reserved : port;
        }
        // Each attempt can wait seconds on the router: a stop between them ends them (a mapping made is removed below)
        for (int attempt = 0; attempt < kAttempts && !mapped && !Stopping(); attempt++)
        {
            int result = add();
            if (result == kOnlyPermanentLeases)
            {
                lease = "0";
                result = add();
            }
            mapped = result == UPNPCOMMAND_SUCCESS;
            first = first ? first : result;
            if (result != kConflict && result != kActionFailed)
            {
                break;
            }
            external = std::to_string(1024 + SDL_rand(65536 - 1024));
        }
        char address[64] = "";
        if (mapped && (UPNP_GetExternalIPAddress(urls.controlURL, data.first.servicetype, address) != UPNPCOMMAND_SUCCESS || !address[0]))
        {
            SDL_strlcpy(address, wan, sizeof(address));
        }
        if (!mapped)
        {
            printf("net: upnp: the router refused to open the port (%s)\n", strupnperror(first));
        }
        else
        {
            SDL_SetAtomicInt(&gMapped, atoi(external.c_str()));
            printf("net: upnp: %s:%s%s\n", address, external.c_str(),
                   igd == UPNP_PRIVATEIP_IGD ? " (a private address: another router or the provider's NAT is in front)" : "");
        }
    }
    // Checked every minute, as a router that restarts forgets it, and renewed at half the lease, until StopUpnp
    Uint64 renewed = SDL_GetTicks();
    bool lost = false;
    while (mapped && !SDL_WaitSemaphoreTimeout(gStop, kCheckS * 1000))
    {
        char client[16] = "", internal[6] = "", desc[80] = "", enabled[4] = "", left[16] = "";
        const bool ours = UPNP_GetSpecificPortMappingEntry(urls.controlURL, data.first.servicetype, external.c_str(), "UDP", NULL, client,
                                                           internal, desc, enabled, left) == UPNPCOMMAND_SUCCESS &&
                          !SDL_strcmp(client, lan) && port == internal;
        const bool renew = lease != "0" && SDL_GetTicks() - renewed >= kLeaseS / 2 * 1000;
        if (ours && !renew)
        {
            continue;
        }
        const int result = add();
        renewed = result == UPNPCOMMAND_SUCCESS ? SDL_GetTicks() : renewed;
        if (result != UPNPCOMMAND_SUCCESS && !lost)
        {
            printf("net: upnp: %s failed (%s)\n", ours ? "renewing the port's lease" : "mapping the port again", strupnperror(result));
        }
        else if (result == UPNPCOMMAND_SUCCESS && !ours)
        {
            printf("net: upnp: the router had lost the port's mapping, mapped again\n");
        }
        lost = result != UPNPCOMMAND_SUCCESS;
    }
    if (!mapped)
    {
        SDL_WaitSemaphore(gStop);
    }
    if (mapped)
    {
        SDL_SetAtomicInt(&gMapped, 0);
        UPNP_DeletePortMapping(urls.controlURL, data.first.servicetype, external.c_str(), "UDP", NULL);
        printf("net: upnp: port %s closed on the router\n", external.c_str());
    }
    if (igd != UPNP_NO_IGD)
    {
        FreeUPNPUrls(&urls);
    }
    return 0;
}
} // namespace

// Winsock (Windows) must be started already: the server's transport (ENet) does it
void net::StartUpnp(uint16_t port)
{
    if (gThread)
    {
        return;
    }
    gPort = port;
    gStop = SDL_CreateSemaphore(0);
    gPhase = new SDL_AtomicInt();
    gThread = SDL_CreateThread(Run, "upnp", gPhase);
    if (!gThread)
    {
        delete gPhase;
        gPhase = NULL;
        SDL_DestroySemaphore(gStop);
        gStop = NULL;
    }
}

uint16_t net::UpnpPort()
{
    return (uint16_t)SDL_GetAtomicInt(&gMapped);
}

void net::StopUpnp()
{
    if (!gThread)
    {
        return;
    }
    if (SDL_CompareAndSwapAtomicInt(gPhase, kDiscovering, kAbandoned))
    {
        SDL_DetachThread(gThread);
    }
    else
    {
        SDL_SignalSemaphore(gStop);
        SDL_WaitThread(gThread, NULL);
        delete gPhase;
    }
    gThread = NULL;
    gPhase = NULL;
    SDL_DestroySemaphore(gStop);
    gStop = NULL;
}
#endif
