// port/net (port/docs/netcode.md, "Playing"): see server_list.hpp.
#include "server_list.hpp"
#include "cmdline.hpp"
#include "maps.hpp"
#include "port/src/build_id.hpp"
#include "session/listing.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <enet/enet.h>
#include <memory>
#include <stdlib.h>
#include <string.h>

namespace
{
// A GET in the background; a newer one leaves an older one's result to itself
struct Job
{
    SDL_Mutex* lock = SDL_CreateMutex();
    std::string url, body;
    net::FetchState state = net::kFetching;
    ~Job()
    {
        SDL_DestroyMutex(lock);
    }
};

// With curl, else wget (the update check's way): the coordinator answered (an HTTP error is kNotFound) or not
net::FetchState HttpGet(const std::string& url, std::string* body)
{
    const char* commands[][7] = {{"curl", "-sf", "--max-time", "5", url.c_str(), NULL, NULL},
                                 {"wget", "-qO-", "--timeout=5", "--tries=1", url.c_str(), NULL, NULL}};
    for (int i = 0; i < 2; i++)
    {
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, commands[i]);
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
#if defined(SDL_PLATFORM_WINDOWS)
        // Else Windows opens a console window for curl
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
        SDL_Process* process = SDL_CreateProcessWithProperties(props);
        SDL_DestroyProperties(props);
        if (!process)
        {
            continue; // not installed: the other one
        }
        size_t size = 0;
        int code = -1;
        char* out = (char*)SDL_ReadProcess(process, &size, &code);
        body->assign(out ? out : "", out ? size : 0);
        SDL_free(out);
        SDL_DestroyProcess(process);
        const int httpError = i == 0 ? 22 : 8;
        return code == 0 ? net::kFetched : code == httpError ? net::kNotFound : net::kUnreachable;
    }
    return net::kUnreachable;
}

int SDLCALL Run(void* data)
{
    std::shared_ptr<Job>* job = (std::shared_ptr<Job>*)data;
    std::string body;
    const net::FetchState state = HttpGet((*job)->url, &body);
    SDL_LockMutex((*job)->lock);
    (*job)->body = body;
    (*job)->state = state;
    SDL_UnlockMutex((*job)->lock);
    delete job;
    return 0;
}

std::shared_ptr<Job> Start(const std::string& path)
{
    std::string host;
    uint16_t port = net::kCoordinatorPort;
    net::ParseAddress(net::CoordinatorAddress(), &host, &port);
    std::shared_ptr<Job> job = std::make_shared<Job>();
    job->url = "http://" + host + ":" + std::to_string(port) + path;
    SDL_Log("Network page: fetching %s", job->url.c_str());
    SDL_Thread* thread = SDL_CreateThread(Run, "http get", new std::shared_ptr<Job>(job));
    if (thread)
    {
        SDL_DetachThread(thread);
    }
    else
    {
        job->state = net::kUnreachable;
    }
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

// The coordinator's JSON, an object or an array of flat objects: their strings, numbers and booleans by key
struct Json
{
    const char* p;

    void Space()
    {
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        {
            p++;
        }
    }

    bool String(std::string* out)
    {
        Space();
        if (*p != '"')
        {
            return false;
        }
        for (p++; *p && *p != '"'; p++)
        {
            if (*p == '\\' && p[1])
            {
                p++;
                out->push_back(*p == 'u' ? '?' : *p == 'n' || *p == 't' || *p == 'r' ? ' ' : *p);
                p += *p == 'u' ? strnlen(p + 1, 4) : 0;
            }
            else
            {
                out->push_back(*p);
            }
        }
        return *p == '"' && p++;
    }

    // One value as text: a string's contents, a number's or a literal's characters
    bool Value(std::string* out)
    {
        Space();
        if (*p == '"')
        {
            return String(out);
        }
        while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n')
        {
            out->push_back(*p++);
        }
        return !out->empty();
    }

    bool Object(net::ListedGame* g)
    {
        Space();
        if (*p++ != '{')
        {
            return false;
        }
        for (;;)
        {
            Space();
            if (*p == '}')
            {
                p++;
                return true;
            }
            std::string key, value;
            if (!String(&key) || (Space(), *p++ != ':') || !Value(&value))
            {
                return false;
            }
            std::string* text[] = {&g->name, &g->map, &g->version, &g->code, &g->address, &g->region};
            const char* keys[] = {"name", "map", "version", "code", "address", "region"};
            for (int i = 0; i < 6; i++)
            {
                *text[i] = key == keys[i] ? value : *text[i];
            }
            g->players = key == "players" ? atoi(value.c_str()) : g->players;
            g->max = key == "max" ? atoi(value.c_str()) : g->max;
            g->reachable = key == "reachable" ? value == "true" : g->reachable;
            Space();
            if (*p == ',')
            {
                p++;
            }
        }
    }
};

void Finish(net::ListedGame& g)
{
    g.sameBuild = g.version == std::string(port_BuildId()).substr(0, 40);
    g.map = net::MapTitle(g.map); // the name players know it by, if this game has the map
}

std::vector<net::ListedGame> Parse(const std::string& body, bool* ok)
{
    std::vector<net::ListedGame> games;
    Json json = {body.c_str()};
    json.Space();
    *ok = *json.p == '[';
    for (json.p++; *ok;)
    {
        json.Space();
        if (*json.p == ']')
        {
            break;
        }
        net::ListedGame g;
        *ok = json.Object(&g);
        Finish(g);
        games.push_back(g);
        json.Space();
        json.p += *json.p == ',';
    }
    return games;
}

std::shared_ptr<Job> gListJob, gCodeJob;
std::vector<net::ListedGame> gGames;
net::FetchState gListState = net::kFetched;

// The info queries to the listed servers with an address, from a thread and a socket of their own so the ping isn't
// counted in frames: sent up to three times a second apart, answers taken as they come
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
        for (const Uint64 end = SDL_GetTicks() + 1000; SDL_GetTicks() < end;)
        {
            enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
            enet_socket_wait(socket, &condition, (enet_uint32)(end - SDL_GetTicks()));
            Receive(socket, *p, sent);
        }
    }
    enet_socket_destroy(socket);
    return 0;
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
        a.port = gGames[i].reachable && port && enet_address_set_host_ip(&a, host.c_str()) == 0 ? port : 0;
    }
    SDL_Thread* thread = enet_initialize() == 0 ? SDL_CreateThread(Ping, "server list pings", new std::shared_ptr<Pings>(gPings)) : NULL;
    if (thread)
    {
        SDL_DetachThread(thread);
    }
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
    if (gListState == kFetching && gListJob && State(gListJob, &body) != kFetching)
    {
        bool ok = false;
        gGames = State(gListJob, &body) == kFetched ? Parse(body, &ok) : std::vector<ListedGame>();
        gListState = ok ? kFetched : kUnreachable;
        gGames = ok ? gGames : std::vector<ListedGame>();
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
    Json json = {body.c_str()};
    *game = ListedGame();
    if (!json.Object(game))
    {
        return kUnreachable;
    }
    Finish(*game);
    return kFetched;
}
