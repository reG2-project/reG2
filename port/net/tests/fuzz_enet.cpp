// libFuzzer target for the datagrams anyone can send to a server's or a client's UDP socket: ENet's protocol (port/net/enet,
// with reG2's changes) under the transport (transport/enet_transport.cpp: its intercept, the raw datagrams, the punch
// replies, the peers per address). The sockets are real but ENet's reads, sends, waits and clock are the input's
// (-Wl,--wrap, port/net/scripts/fuzz_net.sh), and its random numbers fixed, so a run is the same every time.
// The first byte picks the host: 0 a server (CreateServerTransport), 1 a client connecting (CreateClientTransport), 2 a
// client joining by code (CreatePunchTransport, the coordinator at 127.0.0.1:27952). Then datagrams, each a header
// byte (its sender in the low 3 bits: 0 127.0.0.1:27920, the server a client connects to, 1 the coordinator, 2..7
// others, 5..7 off the loopback; bits 3..4 what the host does then: 1 a reliable send to its newest peer, 2 an unreliable
// one, 3 that peer disconnected; bits 5..7 the time that passes, in 40 ms), its length (2 bytes, little-endian) and that
// many bytes. Each event the transport gives is checked: a known peer, a known channel, at most kMaxPacket.
// FUZZ_SEEDS=<dir> writes seeds: a server and a client over an in-memory loopback, each host's datagrams received.
#include "core/protocol.hpp"
#include "transport/transport.hpp"
#include <enet/enet.h>
#include <deque>
#include <map>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#undef fopen // the compat layer's port_fopen

using namespace net;

namespace
{
void Check(bool ok, const char* what)
{
    if (!ok)
    {
        fprintf(stderr, "fuzz: check failed: %s\n", what);
        abort();
    }
}

struct Datagram
{
    ENetAddress from;
    std::vector<uint8_t> data;
};

// The in-memory network: each socket's port (its bind's, or one made up) and what waits for it
std::map<int, uint16_t> gPorts;
std::map<int, std::deque<Datagram>> gQueues;
enet_uint32 gNow = 1000000;
bool gLoopback; // seeding: sends between our sockets are delivered
std::vector<Datagram>* gTrace; // seeding: what this socket received
int gTraced = -1;
int gNewest = -1; // the socket made last

uint16_t PortOf(int socket)
{
    auto it = gPorts.find(socket);
    if (it == gPorts.end())
    {
        it = gPorts.emplace(socket, (uint16_t)(50000 + socket)).first;
    }
    return it->second;
}

ENetAddress Sender(int index)
{
    ENetAddress a;
    a.host = index >= 5 ? ENET_HOST_TO_NET_32(0x0A000000 + index) : ENET_HOST_TO_NET_32(0x7F000001);
    a.port = index == 0 ? 27920 : index == 1 ? 27952 : (uint16_t)(40000 + index);
    return a;
}
} // namespace

extern "C"
{
int __real_enet_socket_bind(ENetSocket socket, const ENetAddress* address);
ENetSocket __real_enet_socket_create(ENetSocketType type);
int __real_enet_socket_get_address(ENetSocket socket, ENetAddress* address);
ENetHost* __real_enet_host_create(const ENetAddress* address, size_t peerCount, size_t channelLimit, enet_uint32 incomingBandwidth,
                                  enet_uint32 outgoingBandwidth);
void __real_enet_socket_destroy(ENetSocket socket);

ENetSocket __wrap_enet_socket_create(ENetSocketType type)
{
    const ENetSocket socket = __real_enet_socket_create(type);
    gNewest = socket;
    return socket;
}

int __wrap_enet_socket_bind(ENetSocket socket, const ENetAddress* address)
{
    ENetAddress any = *address;
    any.port = 0;
    gPorts[socket] = address->port;
    return __real_enet_socket_bind(socket, &any);
}

int __wrap_enet_socket_get_address(ENetSocket socket, ENetAddress* address)
{
    address->host = ENET_HOST_TO_NET_32(0x7F000001);
    address->port = PortOf(socket);
    return 0;
}

void __wrap_enet_socket_destroy(ENetSocket socket)
{
    gPorts.erase(socket);
    gQueues.erase(socket);
    __real_enet_socket_destroy(socket);
}

int __wrap_enet_socket_send(ENetSocket socket, const ENetAddress* address, const ENetBuffer* buffers, size_t bufferCount)
{
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < bufferCount; i++)
    {
        bytes.insert(bytes.end(), (const uint8_t*)buffers[i].data, (const uint8_t*)buffers[i].data + buffers[i].dataLength);
    }
    Check(bytes.size() <= ENET_PROTOCOL_MAXIMUM_MTU, "a datagram bigger than ENet's maximum MTU");
    for (auto& p : gPorts)
    {
        if (gLoopback && p.second == address->port && p.first != socket)
        {
            Datagram d;
            d.from.host = ENET_HOST_TO_NET_32(0x7F000001);
            d.from.port = PortOf(socket);
            d.data = bytes;
            gQueues[p.first].push_back(d);
        }
    }
    return (int)bytes.size();
}

int __wrap_enet_socket_receive(ENetSocket socket, ENetAddress* address, ENetBuffer* buffers, size_t bufferCount)
{
    std::deque<Datagram>& q = gQueues[socket];
    if (q.empty())
    {
        return 0;
    }
    Datagram d = q.front();
    q.pop_front();
    if (socket == gTraced && gTrace)
    {
        gTrace->push_back(d);
    }
    size_t room = 0;
    for (size_t i = 0; i < bufferCount; i++)
    {
        room += buffers[i].dataLength;
    }
    if (d.data.size() > room)
    {
        return -2; // as recvmsg's MSG_TRUNC
    }
    size_t at = 0;
    for (size_t i = 0; i < bufferCount && at < d.data.size(); i++)
    {
        const size_t n = std::min(buffers[i].dataLength, d.data.size() - at);
        memcpy(buffers[i].data, d.data.data() + at, n);
        at += n;
    }
    if (address)
    {
        *address = d.from;
    }
    return (int)d.data.size();
}

int __wrap_enet_socket_wait(ENetSocket socket, enet_uint32* condition, enet_uint32 timeout)
{
    *condition = (*condition & ENET_SOCKET_WAIT_RECEIVE) && !gQueues[socket].empty() ? ENET_SOCKET_WAIT_RECEIVE : ENET_SOCKET_WAIT_NONE;
    if (*condition == ENET_SOCKET_WAIT_NONE)
    {
        gNow += timeout; // the time it would have waited
    }
    return 0;
}

enet_uint32 __wrap_enet_time_get(void)
{
    return gNow;
}

enet_uint32 __wrap_enet_host_random_seed(void)
{
    return 0x5EED;
}

ENetHost* __wrap_enet_host_create(const ENetAddress* address, size_t peerCount, size_t channelLimit, enet_uint32 incomingBandwidth,
                                  enet_uint32 outgoingBandwidth)
{
    ENetHost* host = __real_enet_host_create(address, peerCount, channelLimit, incomingBandwidth, outgoingBandwidth);
    if (host)
    {
        host->randomSeed = 0x12345678; // else from the host's address
    }
    return host;
}
}

// std::random_device (the punch's nonce): fixed, so that a reply can match it (bytes 1 2 3 4, as in coordinator_wire.txt)
extern "C" unsigned int __wrap__ZNSt13random_device9_M_getvalEv(void*)
{
    return 0x04030201;
}

namespace
{
// The transport's events: each one sane; the host's reactions as the header byte asks
void Drain(Transport& t, uint8_t action, uint32_t* pNewest, std::map<uint32_t, bool>& peers)
{
    TransportEvent e;
    static const bool sVerbose = getenv("FUZZ_VERBOSE") != NULL;
    for (int n = 0; n < 1000 && t.Poll(e); n++)
    {
        if (sVerbose)
        {
            printf("fuzz: event %d peer %u channel %u, %zu bytes\n", (int)e.type, e.peer, e.channel, e.data.size());
        }
        if (e.type == TransportEvent::kConnect)
        {
            Check(!peers[e.peer], "a connect for a peer already connected");
            peers[e.peer] = true;
            *pNewest = e.peer;
        }
        else if (e.type == TransportEvent::kDisconnect)
        {
            peers[e.peer] = false;
        }
        else if (e.type == TransportEvent::kReceive)
        {
            Check(peers[e.peer], "a receive from a peer not connected");
            Check(e.channel < kChannelCount && e.data.size() <= kMaxPacket, "a receive beyond the limits");
        }
    }
    static const uint8_t kMessage[1500] = {kMsgSnapshot};
    if (action == 1)
    {
        t.Send(*pNewest, kChannelReliable, kMessage, sizeof(kMessage), true);
    }
    else if (action == 2)
    {
        t.Send(*pNewest, kChannelUnreliable, kMessage, 200, false);
    }
    else if (action == 3)
    {
        t.Disconnect(*pNewest);
    }
    t.Flush();
}

Transport* NewHost(int kind, int* pSocket)
{
    std::string error;
    Transport* t = kind == 0   ? CreateServerTransport(27920, 8, &error)
                   : kind == 1 ? CreateClientTransport("127.0.0.1", 27920, &error)
                               : CreatePunchTransport("127.0.0.1", 27952, "KX7Q2M", &error);
    Check(t != NULL, error.c_str());
    *pSocket = gNewest;
    PortOf(gNewest);
    return t;
}

void Run(int kind, const uint8_t* data, size_t size)
{
    gQueues.clear();
    gLoopback = false;
    int socket = -1;
    std::unique_ptr<Transport> t(NewHost(kind, &socket));
    uint32_t newest = 0;
    std::map<uint32_t, bool> peers;
    Drain(*t, 0, &newest, peers);
    while (size >= 3)
    {
        const uint8_t head = data[0];
        size_t n = data[1] | data[2] << 8;
        data += 3, size -= 3;
        n = n < size ? n : size;
        Datagram d;
        d.from = Sender(head & 7);
        d.data.assign(data, data + n);
        data += n, size -= n;
        gNow += (head >> 5) * 40;
        gQueues[socket].push_back(d);
        Drain(*t, (head >> 3) & 3, &newest, peers);
    }
    gNow += 1000;
    Drain(*t, 0, &newest, peers);
}

// A server and a client over the loopback: a join, a hello, a welcome in fragments, commands and snapshots, a leave
void WriteSeeds(const char* dir)
{
    gQueues.clear();
    gLoopback = true;
    std::vector<Datagram> toServer, toClient;
    int serverSocket = -1, clientSocket = -1;
    std::unique_ptr<Transport> server(NewHost(0, &serverSocket));
    std::unique_ptr<Transport> client(NewHost(1, &clientSocket));
    uint8_t big[3000] = {kMsgWelcome};
    uint8_t small[60] = {kMsgCommands};
    uint32_t newest = 0;
    TransportEvent e;
    for (int step = 0; step < 120; step++)
    {
        gNow += 20;
        for (int side = 0; side < 2; side++)
        {
            Transport& t = side ? *client : *server;
            gTraced = side ? clientSocket : serverSocket;
            gTrace = side ? &toClient : &toServer;
            while (t.Poll(e))
            {
                newest = !side && e.type == TransportEvent::kConnect ? e.peer : newest;
                if (side && e.type == TransportEvent::kConnect)
                {
                    t.Send(0, kChannelReliable, small, sizeof(small), true);
                }
                if (!side && e.type == TransportEvent::kReceive && e.channel == kChannelReliable)
                {
                    t.Send(newest, kChannelReliable, big, sizeof(big), true);
                }
            }
            if (step > 10 && step < 100)
            {
                t.Send(side ? 0 : newest, kChannelUnreliable, small, sizeof(small), false);
            }
            if (side && step == 100)
            {
                t.Disconnect(0);
            }
            t.Flush();
        }
    }
    gTrace = NULL;
    for (int side = 0; side < 2; side++)
    {
        std::vector<uint8_t> seed(1, (uint8_t)side);
        for (const Datagram& d : side ? toClient : toServer)
        {
            seed.push_back((uint8_t)(1 << 5)); // from sender 0 (a client: its server), 40 ms later
            seed.push_back((uint8_t)d.data.size());
            seed.push_back((uint8_t)(d.data.size() >> 8));
            seed.insert(seed.end(), d.data.begin(), d.data.end());
        }
        const std::string path = std::string(dir) + (side ? "/client" : "/server");
        FILE* f = fopen(path.c_str(), "wb");
        Check(f && fwrite(seed.data(), 1, seed.size(), f) == seed.size(), "writing a seed");
        fclose(f);
        printf("fuzz: %s, %zu datagrams\n", path.c_str(), (side ? toClient : toServer).size());
    }
    // A punch: the coordinator's cookie, then its reply naming the host (coordinator_wire.txt's vectors)
    const uint8_t cookie[] = {0xFF, 'R', 'G', '2', 0x0C, 1, 2, 3, 4, 11, 12, 13, 14, 15, 16, 17, 18};
    const uint8_t reply[] = {0xFF, 'R', 'G', '2', 0x08, 1, 2, 3, 4, 0, 127, 0, 0, 1, 0x6D, 0x10, 1, 192, 168, 1, 20, 0x6D, 0x10};
    std::vector<uint8_t> seed(1, 2);
    for (const auto& m : {std::vector<uint8_t>(cookie, cookie + sizeof(cookie)), std::vector<uint8_t>(reply, reply + sizeof(reply))})
    {
        seed.push_back(1 | 1 << 5);
        seed.push_back((uint8_t)m.size());
        seed.push_back(0);
        seed.insert(seed.end(), m.begin(), m.end());
    }
    FILE* f = fopen((std::string(dir) + "/punch").c_str(), "wb");
    Check(f && fwrite(seed.data(), 1, seed.size(), f) == seed.size(), "writing a seed");
    fclose(f);
    gLoopback = false;
}
} // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv)
{
    if (const char* dir = getenv("FUZZ_SEEDS"))
    {
        WriteSeeds(dir);
        fflush(stdout);
        _Exit(0);
    }
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1 || data[0] > 2)
    {
        return 0;
    }
    Run(data[0], data + 1, size - 1);
    return 0;
}
