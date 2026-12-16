// port/net (port/docs/netcode.md, "Hosting a game"): see host.hpp.
#include "host.hpp"
#include "transport/transport.hpp"
#include <SDL3/SDL.h>
#include <enet/enet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace
{
std::string gProgram;
SDL_Mutex* gLock;
SDL_Process* gProcess; // the reader's (Read) until it ends: it destroys it
SDL_Thread* gReader;
net::HostStatus gStatus;
Uint64 gStopMs; // StopHost's time: a server still there 10 s later is killed

void Lock()
{
    if (!gLock)
    {
        gLock = SDL_CreateMutex();
    }
    SDL_LockMutex(gLock);
}

// One of the server's lines: its status line, and the last line it printed for its end's reason. Only a line that
// starts with "status: " is the status: the others may hold what players typed (their names). Every line also goes to
// the game's log
void Line(const std::string& line)
{
    SDL_Log("server: %s", line.c_str());
    int port = 0;
    char upnp[16], address[64], coordinator[16];
    Lock();
    if (sscanf(line.c_str(), "status: port=%d upnp=%15s public=%63s coordinator=%15s", &port, upnp, address, coordinator) == 4)
    {
        gStatus.port = port;
        gStatus.upnp = upnp;
        gStatus.publicAddress = address;
        gStatus.coordinator = coordinator;
    }
    else if (!line.compare(0, 5, "net: "))
    {
        gStatus.ended = line.substr(5); // its reason if it ends now
    }
    SDL_UnlockMutex(gLock);
}

// The server's output (stdout and stderr) as it comes, till it ends: else a full pipe would stop it
int SDLCALL Read(void*)
{
    SDL_IOStream* out = SDL_GetProcessOutput(gProcess);
    std::string pending;
    char buffer[4096];
    bool killed = false;
    for (;;)
    {
        const size_t n = out ? SDL_ReadIO(out, buffer, sizeof(buffer)) : 0;
        if (n == 0 && out && SDL_GetIOStatus(out) == SDL_IO_STATUS_NOT_READY)
        {
            Lock();
            const bool late = gStopMs && SDL_GetTicks() > gStopMs + 10000;
            SDL_UnlockMutex(gLock);
            if (late && !killed)
            {
                SDL_Log("Host: the server didn't end 10 s after its stop, killing it");
                SDL_KillProcess(gProcess, true);
                killed = true;
            }
            SDL_Delay(50);
            continue;
        }
        if (n == 0)
        {
            break;
        }
        pending.append(buffer, n);
        for (size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1))
        {
            Line(pending.substr(0, end > 0 && pending[end - 1] == '\r' ? end - 1 : end));
        }
    }
    int code = 0;
    SDL_WaitProcess(gProcess, true, &code);
    // Out of StopHost's reach before it is freed
    Lock();
    SDL_Process* process = gProcess;
    gProcess = NULL;
    SDL_UnlockMutex(gLock);
    SDL_DestroyProcess(process);
    SDL_Log("Host: the server ended, exit code %d", code);
    Lock();
    gStatus.running = false;
    gStatus.ended = code == 0 || gStatus.ended.empty() ? "the server ended" : gStatus.ended;
    SDL_UnlockMutex(gLock);
    return 0;
}

std::string Program()
{
    const bool absolute = gProgram[0] == '/' || gProgram[0] == '\\' || (gProgram.size() > 1 && gProgram[1] == ':');
    if (absolute)
    {
        return gProgram;
    }
    const size_t slash = gProgram.find_last_of("/\\");
    const char* base = SDL_GetBasePath();
    return std::string(base ? base : "") + gProgram.substr(slash == std::string::npos ? 0 : slash + 1);
}
} // namespace

void net::SetHostProgram(const char* argv0)
{
    gProgram = argv0 && *argv0 ? argv0 : "reg2";
}

bool net::StartHost(const HostSettings& settings, std::string* error)
{
    if (gReader)
    {
        Lock();
        const bool running = gStatus.running;
        SDL_UnlockMutex(gLock);
        if (running)
        {
            *error = "the last server is still ending, try again";
            return false;
        }
        SDL_WaitThread(gReader, NULL);
        gReader = NULL;
    }
    char* folder = SDL_GetCurrentDirectory();
    std::vector<std::string> args = {Program(), "--server", "--exit-on-eof", "--upnp", "--data", folder ? folder : ".",
                                     "--players", std::to_string(settings.players), "--gametype", std::to_string(settings.gameType)};
    SDL_free(folder);
    if (settings.listed)
    {
        args.push_back("--public");
    }
    if (!settings.password.empty())
    {
        args.insert(args.end(), {"--password", settings.password});
    }
    if (!settings.map.empty())
    {
        args.insert(args.end(), {"--map", settings.map});
    }
    if (settings.bots > 0)
    {
        args.insert(args.end(), {"--bots", std::to_string(settings.bots)});
    }
    if (!settings.title.empty())
    {
        args.insert(args.end(), {"--title", settings.title});
    }
    std::vector<const char*> argv;
    std::string line;
    for (size_t i = 0; i < args.size(); i++)
    {
        argv.push_back(args[i].c_str());
        line += (line.empty() ? "" : " ") + (i > 0 && args[i - 1] == "--password" ? std::string("*") : args[i]);
    }
    argv.push_back(NULL);
    // The server's log comes through its stdout, into the game's
    SDL_Environment* env = SDL_CreateEnvironment(true);
    SDL_UnsetEnvironmentVariable(env, "GTA2_LOG_FILE");
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
#if defined(SDL_PLATFORM_WINDOWS)
    // Else Windows opens a console window for it
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(env);
    SDL_Log("Host: %s %s", process ? "started" : "couldn't start", line.c_str());
    if (!process)
    {
        *error = std::string("couldn't start the server: ") + SDL_GetError();
        return false;
    }
    Lock();
    gProcess = process;
    gStatus = HostStatus();
    gStatus.running = true;
    gStatus.lan = LanAddress();
    gStatus.listed = settings.listed;
    gStopMs = 0;
    SDL_UnlockMutex(gLock);
    gReader = SDL_CreateThread(Read, "host server", NULL);
    if (!gReader)
    {
        *error = std::string("couldn't start the server: ") + SDL_GetError();
        SDL_KillProcess(process, true);
        SDL_WaitProcess(process, true, NULL);
        SDL_DestroyProcess(process);
        Lock();
        gProcess = NULL;
        gStatus.running = false;
        SDL_UnlockMutex(gLock);
        return false;
    }
    return true;
}

net::HostStatus net::GetHostStatus()
{
    Lock();
    const HostStatus status = gStatus;
    SDL_UnlockMutex(gLock);
    return status;
}

void net::StopHost()
{
    Lock();
    if (gProcess && !gStopMs)
    {
        gStopMs = SDL_GetTicks();
        SDL_CloseIO(SDL_GetProcessInput(gProcess));
        SDL_Log("Host: stopping the server");
    }
    SDL_UnlockMutex(gLock);
}

std::string net::LanAddress()
{
    if (enet_initialize() != 0)
    {
        return "";
    }
    ENetAddress address = {};
    enet_address_set_host_ip(&address, "1.1.1.1");
    address.host = net::LocalAddressToward(net::RawAddress{address.host, 53});
    char text[64] = "";
    if (address.host)
    {
        enet_address_get_host_ip(&address, text, sizeof(text));
    }
    enet_deinitialize();
    return text;
}

bool net::HostStatus::Checked() const
{
    return coordinator != "pending" && coordinator != "checking" && (upnp != "pending" || coordinator == "reachable");
}

net::HostReach net::GetHostReach(const HostStatus& s, bool brief)
{
    HostReach r;
    // The fonts have no ':', an address's port is written out
    const std::string port = s.port && s.port != 27920 ? " port " + std::to_string(s.port) : "";
    r.lan = s.lan.empty() ? "No network found. Only this computer can join" : "On your network at " + s.lan + port;
    const size_t colon = s.publicAddress.rfind(':');
    const std::string internet = colon == std::string::npos ? "" : s.publicAddress.substr(0, colon) + " port " + s.publicAddress.substr(colon + 1);
    if (s.coordinator == "reachable")
    {
        r.internet = "From the internet at " + internet;
    }
    else if (!s.Checked())
    {
        r.internet = s.upnp == "pending" ? "Opening your router..." : "Checking access from the internet...";
    }
    else if (s.coordinator == "unreachable" && s.upnp == "private")
    {
        r.internet = brief ? "No public address, CGNAT or mobile. Another player must host" : "No public address (CGNAT or mobile). Another player must host.";
    }
    else if (s.coordinator == "unreachable")
    {
        r.unreachable = true;
        // A router that opened its port by UPnP leaves the firewall as the likely block
        const std::string open = "Open UDP port " + std::to_string(s.port) + " on your router";
        r.internet = s.upnp == "open" ? (brief ? "Not reachable from the internet. Allow the game in your firewall"
                                               : "Not reachable from the internet. Your router opened its port: allow the game in your firewall.")
                     : brief          ? "Not reachable from the internet. " + open
                                      : "Not reachable from the internet. " + open + " and allow the game in your firewall.";
    }
    return r;
}
