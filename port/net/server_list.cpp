// port/net (port/docs/netcode.md, "Playing"): see server_list.hpp.
#include "server_list.hpp"
#include "cmdline.hpp"
#include "maps.hpp"
#include "port/src/build_id.hpp"
#include "session/listing.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <enet/enet.h>
#if !defined(SDL_PLATFORM_EMSCRIPTEN)
extern "C"
{
    #include "miniupnpc/src/connecthostport.h"
}
#endif
#include <memory>
#include <stdlib.h>
#include <string.h>

namespace
{
// A GET in the background; a newer one leaves an older one's result to itself
struct Job
{
    SDL_Mutex* lock = SDL_CreateMutex();
    std::string host, path, body;
    uint16_t port = 0;
    net::FetchState state = net::kFetching;
    ~Job()
    {
        SDL_DestroyMutex(lock);
    }
};

const size_t kMaxBody = 4 << 20; // bytes: about 15000 listings
const Uint64 kFetchMs = 8000;

#if !defined(SDL_PLATFORM_EMSCRIPTEN)
// HTTP/1.0 on a socket from miniupnpc's connect (no curl or wget, which Android lacks): the body comes unchunked until
// the connection closes, read as it comes so an answer too large or too slow is cut short. The coordinator answered
// that it has no such thing (404: kNotFound) or not
net::FetchState HttpGet(const std::string& host, uint16_t port, const std::string& path, std::string* body)
{
    if (enet_initialize() != 0) // Windows' sockets
    {
        return net::kUnreachable;
    }
    const Uint64 end = SDL_GetTicks() + kFetchMs;
    const ENetSocket s = connecthostport(host.c_str(), port, 0);
    std::string answer;
    bool done = false;
    if (!ISINVALID(s))
    {
        const std::string request = "GET " + path + " HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
        ENetBuffer buffer;
        buffer.data = (void*)request.data();
        buffer.dataLength = request.size();
        char data[4096];
        bool failed = enet_socket_send(s, NULL, &buffer, 1) != (int)request.size();
        for (Uint64 now; !failed && !done && (now = SDL_GetTicks()) < end && answer.size() <= kMaxBody + sizeof(data);)
        {
            enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
            if (enet_socket_wait(s, &condition, (enet_uint32)(end - now)) != 0)
            {
                break;
            }
            if (condition & ENET_SOCKET_WAIT_RECEIVE)
            {
                buffer.data = data;
                buffer.dataLength = sizeof(data);
                const int n = enet_socket_receive(s, NULL, &buffer, 1);
                answer.append(data, n > 0 ? (size_t)n : 0);
                done = n == 0; // readable with nothing to read: closed
                failed = n < 0;
            }
        }
        done = done && !failed;
        enet_socket_destroy(s);
    }
    enet_deinitialize();
    const size_t headers = answer.find("\r\n\r\n");
    int status = 0;
    if (!done || headers == std::string::npos || sscanf(answer.c_str(), "HTTP/%*d.%*d %d", &status) != 1)
    {
        return net::kUnreachable;
    }
    body->assign(answer, headers + 4, std::string::npos);
    return status == 200 ? net::kFetched : status == 404 ? net::kNotFound : net::kUnreachable;
}

int SDLCALL Run(void* data)
{
    std::shared_ptr<Job>* job = (std::shared_ptr<Job>*)data;
    std::string body;
    const net::FetchState state = HttpGet((*job)->host, (*job)->port, (*job)->path, &body);
    SDL_LockMutex((*job)->lock);
    (*job)->body = body;
    (*job)->state = state;
    SDL_UnlockMutex((*job)->lock);
    delete job;
    return 0;
}

#endif

std::shared_ptr<Job> Start(const std::string& path)
{
    std::shared_ptr<Job> job = std::make_shared<Job>();
    job->port = net::kCoordinatorPort;
    net::ParseAddress(net::CoordinatorAddress(), &job->host, &job->port);
    job->path = path;
    const std::string url = "http://" + job->host + ":" + std::to_string(job->port) + path;
    SDL_Log("Network page: fetching %s", url.c_str());
#if defined(SDL_PLATFORM_EMSCRIPTEN)
    job->state = net::kUnreachable; // no sockets nor threads: the web's page offers no list (menu.cpp)
#else
    SDL_Thread* thread = SDL_CreateThread(Run, "http get", new std::shared_ptr<Job>(job));
    if (thread)
    {
        SDL_DetachThread(thread);
    }
    else
    {
        job->state = net::kUnreachable;
    }
#endif
    return job;
}

net::FetchState State(const std::shared_ptr<Job>& job, std::string* body)
{
    if (!job)
    {
        return net::kUnreachable;
    }
    SDL_LockMutex(job->lock);
    const net::FetchState state = job->state;
    *body = job->body;
    SDL_UnlockMutex(job->lock);
    return state;
}

void Finish(net::ListedGame& g)
{
    // Bounded, as a row is fitted to its width each frame
    g.name.resize(std::min<size_t>(g.name.size(), 40));
    g.map.resize(std::min<size_t>(g.map.size(), 40));
    g.mode.resize(std::min<size_t>(g.mode.size(), 8));
    g.sameBuild = g.version == std::string(port_BuildId()).substr(0, 40);
    g.map = net::MapTitle(g.map); // the name players know it by, if this game has the map
}

std::shared_ptr<Job> gListJob, gCodeJob;
std::vector<net::ListedGame> gGames;
net::FetchState gListState = net::kFetched;

// The info queries to the listed servers with an address, from a thread and a socket of their own so the ping isn't
// counted in frames: sent up to three times a second apart, answers taken as they come. The thread owns the sockets'
// initialisation (enet_initialize in StartPings, enet_deinitialize as it ends)
struct Pings
{
    SDL_Mutex* lock = SDL_CreateMutex();
    std::vector<ENetAddress> to; // port 0: not queried
    std::vector<int> ms; // -1 until answered
    std::vector<net::ListingInfo> info;
    ~Pings()
    {
        SDL_DestroyMutex(lock);
    }
};
std::shared_ptr<Pings> gPings;

void Receive(ENetSocket socket, Pings& p, const Uint64 sent[3][256])
{
    uint8_t data[512];
    ENetBuffer buffer;
    buffer.data = data;
    buffer.dataLength = sizeof(data);
    ENetAddress from;
    for (int n; (n = enet_socket_receive(socket, &from, &buffer, 1)) > 0;)
    {
        uint32_t nonce = 0;
        net::ListingInfo info;
        if (!net::ParseInfo(data, (size_t)n, &nonce, &info) || (nonce & 0xFF) >= p.to.size() || nonce >> 8 >= 3)
        {
            continue;
        }
        const size_t at = nonce & 0xFF;
        SDL_LockMutex(p.lock);
        if (p.ms[at] < 0 && from.host == p.to[at].host && from.port == p.to[at].port)
        {
            p.ms[at] = (int)((SDL_GetTicksNS() - sent[nonce >> 8][at]) / 1000000);
            p.info[at] = info;
        }
        SDL_UnlockMutex(p.lock);
    }
}

int SDLCALL Ping(void* data)
{
    std::shared_ptr<Pings> p = *(std::shared_ptr<Pings>*)data;
    delete (std::shared_ptr<Pings>*)data;
    const ENetSocket socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (socket == ENET_SOCKET_NULL)
    {
        enet_deinitialize();
        return 0;
    }
    enet_socket_set_option(socket, ENET_SOCKOPT_NONBLOCK, 1);
    Uint64 sent[3][256] = {}; // by the nonce's round and game
    for (uint32_t round = 0; round < 3; round++)
    {
        bool waiting = false;
        for (size_t i = 0; i < p->to.size(); i++)
        {
            SDL_LockMutex(p->lock);
            const bool ask = p->to[i].port && p->ms[i] < 0;
            SDL_UnlockMutex(p->lock);
            if (ask)
            {
                const std::vector<uint8_t> request = net::InfoRequest(round << 8 | (uint32_t)i);
                ENetBuffer buffer;
                buffer.data = (void*)request.data();
                buffer.dataLength = request.size();
                sent[round][i] = SDL_GetTicksNS();
                enet_socket_send(socket, &p->to[i], &buffer, 1);
                waiting = true;
            }
        }
        if (!waiting)
        {
            break;
        }
        for (const Uint64 end = SDL_GetTicks() + 1000;;)
        {
            const Uint64 now = SDL_GetTicks();
            if (now >= end)
            {
                break;
            }
            enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
            enet_socket_wait(socket, &condition, (enet_uint32)(end - now));
            Receive(socket, *p, sent);
        }
    }
    enet_socket_destroy(socket);
    enet_deinitialize();
    return 0;
}

// A public IPv4 address (network order): not loopback, private, link-local, CGNAT, multicast or reserved, so the list
// can't have the game probe its LAN
bool Pingable(enet_uint32 host)
{
    const uint8_t* b = (const uint8_t*)&host;
    return !(b[0] == 0 || b[0] == 10 || b[0] == 127 || b[0] >= 224 || (b[0] == 169 && b[1] == 254) || (b[0] == 172 && (b[1] & 0xF0) == 16) ||
             (b[0] == 192 && b[1] == 168) || (b[0] == 100 && (b[1] & 0xC0) == 64));
}

void StartPings()
{
    gPings = std::make_shared<Pings>();
    gPings->to.assign(gGames.size(), ENetAddress());
    gPings->ms.assign(gGames.size(), -1);
    gPings->info.assign(gGames.size(), net::ListingInfo());
    for (size_t i = 0; i < gGames.size(); i++)
    {
        std::string host;
        uint16_t port = 0;
        net::ParseAddress(gGames[i].address, &host, &port);
        ENetAddress& a = gPings->to[i];
        a.port = gGames[i].reachable && port && enet_address_set_host_ip(&a, host.c_str()) == 0 && Pingable(a.host) ? port : 0;
    }
#if !defined(SDL_PLATFORM_EMSCRIPTEN)
    if (enet_initialize() != 0)
    {
        return;
    }
    std::shared_ptr<Pings>* pings = new std::shared_ptr<Pings>(gPings);
    SDL_Thread* thread = SDL_CreateThread(Ping, "server list pings", pings);
    if (thread)
    {
        SDL_DetachThread(thread);
    }
    else
    {
        delete pings;
        enet_deinitialize();
    }
#endif
}

// The pings answered so far, with what the servers say of themselves now
void TakePings()
{
    for (size_t i = 0; gPings && i < gGames.size() && i < gPings->ms.size(); i++)
    {
        SDL_LockMutex(gPings->lock);
        const int ms = gPings->ms[i];
        const net::ListingInfo info = gPings->info[i];
        SDL_UnlockMutex(gPings->lock);
        net::ListedGame& g = gGames[i];
        if (ms >= 0 && g.pingMs < 0)
        {
            g.pingMs = ms;
            g.name = info.name;
            g.players = info.players;
            g.max = info.max;
            g.version = info.build;
            g.map = info.map;
            Finish(g);
        }
    }
}
} // namespace

void net::FetchServerList()
{
    gListJob = Start("/servers");
    gListState = kFetching;
}

net::FetchState net::ServerListState()
{
    return gListState;
}

const std::vector<net::ListedGame>& net::ServerList()
{
    return gGames;
}

void net::PollServerList()
{
    std::string body;
    const FetchState state = gListState == kFetching && gListJob ? State(gListJob, &body) : kFetching;
    if (state != kFetching)
    {
        const bool ok = state == kFetched && ParseListedGames(body, &gGames);
        gGames = ok ? gGames : std::vector<ListedGame>();
        gListState = ok ? kFetched : kUnreachable;
        for (ListedGame& g : gGames)
        {
            Finish(g);
        }
        // What can't be joined last: another version, a full game
        std::stable_partition(gGames.begin(), gGames.end(), [](const ListedGame& g) { return g.sameBuild && g.players < g.max; });
        gGames.resize(std::min<size_t>(gGames.size(), 256)); // a query's nonce has a byte for the index
        SDL_Log("Network page: %s, %d games", ok ? "server list fetched" : "couldn't fetch the server list", (int)gGames.size());
        StartPings();
    }
    TakePings();
}

bool net::IsJoinCode(const std::string& text)
{
    const char* alphabet = "23456789ABCDEFGHJKMNPQRSTUVWXYZ"; // the coordinator's (registry.go)
    std::string upper = text;
    for (char& c : upper)
    {
        c = (char)SDL_toupper((unsigned char)c);
    }
    return upper.size() == 6 && upper.find_first_not_of(alphabet) == std::string::npos;
}

void net::LookUpCode(const std::string& code)
{
    gCodeJob = Start("/code/" + code);
}

net::FetchState net::CodeState(ListedGame* game)
{
    std::string body;
    const FetchState state = State(gCodeJob, &body);
    if (state != kFetched)
    {
        return state;
    }
    if (!ParseListedGame(body, game))
    {
        return kUnreachable;
    }
    Finish(*game);
    return kFetched;
}
