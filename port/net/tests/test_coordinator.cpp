// port/net coordinator wire test (ctest): a server's listing (session/listing.cpp) against a fake coordinator, both on
// the loopback, and the client transport's guard against third parties.
#include "check.hpp"
#include "../session/coordinator_wire.hpp"
#include "../session/listing.hpp"
#include "../transport/transport.hpp"
#include <enet/enet.h>
#include <chrono>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <stdio.h>
#include <string.h>
#include <string>
#include <thread>
#include <vector>

using namespace net::wire;

// cmdline.cpp, which the listing reads its coordinator's address with, checks --bot names: no bots here
namespace net
{
class BotBrain
{
  public:
    virtual ~BotBrain() {}
};
std::unique_ptr<BotBrain> CreateBotBrain(const std::string&)
{
    return nullptr;
}
} // namespace net

namespace
{
const uint32_t kLoopback = ENET_HOST_TO_NET_32(0x7F000001);

// A plain UDP socket on the loopback (127.0.0.1, or another 127.x address: <host>), standing for the coordinator, a
// relay or a stranger
struct Udp
{
    ENetSocket s;
    uint16_t port;
    bool bound;

    explicit Udp(uint32_t host = kLoopback)
    {
        s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        ENetAddress a;
        a.host = host;
        a.port = 0;
        bound = enet_socket_bind(s, &a) == 0;
        enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1);
        enet_socket_get_address(s, &a);
        port = a.port;
    }
    ~Udp()
    {
        enet_socket_destroy(s);
    }
    void Send(uint16_t to, const std::vector<uint8_t>& b)
    {
        ENetAddress a;
        a.host = kLoopback;
        a.port = to;
        ENetBuffer buf;
        buf.data = (void*)b.data();
        buf.dataLength = b.size();
        enet_socket_send(s, &a, &buf, 1);
    }
    // The datagrams waiting, each with its sender's port
    std::vector<std::pair<std::vector<uint8_t>, uint16_t>> Receive()
    {
        std::vector<std::pair<std::vector<uint8_t>, uint16_t>> out;
        for (;;)
        {
            uint8_t data[1500];
            ENetBuffer buf;
            buf.data = data;
            buf.dataLength = sizeof(data);
            ENetAddress from;
            const int n = enet_socket_receive(s, &from, &buf, 1);
            if (n <= 0)
            {
                return out;
            }
            out.push_back({std::vector<uint8_t>(data, data + n), from.port});
        }
    }
};

// A server transport and its listing, public through the fake coordinator <coord>
struct Server
{
    net::Transport* t;
    net::Listing listing;
    net::ListingInfo info;

    explicit Server(const Udp& coord)
    {
        std::string error;
        t = net::CreateServerTransport(0, 8, &error);
        CHECK(t);
        listing.Start(t, "http://127.0.0.1:" + std::to_string(coord.port));
        info.name = "test";
        info.max = 6;
    }
    ~Server()
    {
        delete t;
    }
    // Polls for <ms>, the listing updated as the game does each frame
    void Run(int ms)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end)
        {
            net::TransportEvent e;
            while (t->Poll(e))
            {
            }
            listing.Update(info);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
};

std::string Hex(const uint8_t* p, size_t n)
{
    std::string s;
    char x[3];
    for (size_t i = 0; i < n; i++)
    {
        snprintf(x, sizeof(x), "%02x", p[i]);
        s += x;
    }
    return s;
}

net::RawAddress Address(const char* ip, uint16_t port)
{
    ENetAddress a;
    enet_address_set_host_ip(&a, ip);
    return net::RawAddress{a.host, port};
}

bool Same(const net::RawAddress& a, const net::RawAddress& b)
{
    return a.host == b.host && a.port == b.port;
}

// An ack: flags bit 0 reachable, bit 1 listed; the server's public address the loopback at <port>
std::vector<uint8_t> AckMessage(uint32_t nonce, uint8_t flags, const uint8_t token[8], uint16_t port)
{
    std::vector<uint8_t> b;
    Header(b, kAck);
    Put32(b, nonce);
    b.push_back(flags);
    b.push_back(10);
    PutBytes(b, token, 8);
    PutBytes(b, &kLoopback, 4);
    Put16(b, port);
    return b;
}

// The next heartbeat within <ms>: its nonce and source port, or a nonce of 0. Never shorter than an ack
std::pair<uint32_t, uint16_t> NextHeartbeat(Server& server, Udp& coord, int ms)
{
    for (int i = 0; i < ms / 5; i++)
    {
        server.Run(5);
        for (auto& d : coord.Receive())
        {
            const std::vector<uint8_t>& b = d.first;
            if (Type(b.data(), b.size()) == kHeartbeat)
            {
                CHECK(b.size() >= kAckSize);
                return {Get32(b.data() + 6), d.second};
            }
        }
    }
    return {0, 0};
}

// The first ack can't tell of the probe: the next heartbeat comes a few seconds after, and its ack does (not
// reachable, then reachable). A new public port is checked again at once. The address told is the ack's
void TestReachability()
{
    Udp coord;
    Server server(coord);
    const uint8_t token[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(!strcmp(server.listing.State(), "pending") && server.listing.PublicAddress().empty());
    auto hb = NextHeartbeat(server, coord, 1000);
    CHECK(hb.first);
    coord.Send(hb.second, AckMessage(hb.first, 0, token, 27920));
    server.Run(20);
    CHECK(!strcmp(server.listing.State(), "checking") && server.listing.PublicAddress() == "127.0.0.1:27920");
    const auto acked = std::chrono::steady_clock::now();
    hb = NextHeartbeat(server, coord, 5000);
    CHECK(hb.first && std::chrono::steady_clock::now() - acked < std::chrono::milliseconds(4000));
    coord.Send(hb.second, AckMessage(hb.first, 0, token, 27920));
    server.Run(20);
    CHECK(!strcmp(server.listing.State(), "unreachable"));
    coord.Send(hb.second, AckMessage(hb.first, 3, token, 27920));
    server.Run(20);
    CHECK(!strcmp(server.listing.State(), "reachable"));
    server.listing.SetPublicPort(1234);
    CHECK(!strcmp(server.listing.State(), "checking"));
    hb = NextHeartbeat(server, coord, 500);
    CHECK(hb.first);
    coord.Send(hb.second, AckMessage(hb.first, 0, token, 1234));
    server.Run(20);
    CHECK(!strcmp(server.listing.State(), "checking") && server.listing.PublicAddress() == "127.0.0.1:1234");
}

// A short ack is dropped, so no goodbye goes out: one is sent only once acked, with the ack's token
void TestGoodbye()
{
    Udp coord;
    Server server(coord);
    const uint8_t token[8] = {9, 8, 7, 6, 5, 4, 3, 2};
    const auto hb = NextHeartbeat(server, coord, 1000);
    CHECK(hb.first);
    std::vector<uint8_t> shortAck = AckMessage(hb.first, 1, token, 27920);
    shortAck.pop_back();
    coord.Send(hb.second, shortAck);
    server.Run(50);
    server.listing.Goodbye();
    for (auto& g : coord.Receive())
    {
        CHECK(Type(g.first.data(), g.first.size()) != kGoodbye);
    }
    coord.Send(hb.second, AckMessage(hb.first, 1, token, 27920));
    server.Run(50);
    server.listing.Goodbye();
    bool said = false;
    for (auto& g : coord.Receive())
    {
        const std::vector<uint8_t>& b = g.first;
        said |= Type(b.data(), b.size()) == kGoodbye && b.size() == 13 && !memcmp(b.data() + 5, token, 8);
    }
    CHECK(said);
}

// Probes are answered a few a second per source IP, so a stranger's flood doesn't crowd out the others', and always
// from the coordinator's IP, at any port
void TestProbes()
{
    std::string error;
    net::Transport* t = NULL;
    uint16_t port = 27960;
    for (; port < 27990 && !t; port++)
    {
        t = net::CreateServerTransport(port, 8, &error);
    }
    port--;
    CHECK(t);
    Udp coord, prober, stranger(ENET_HOST_TO_NET_32(0x7F000002)), other(ENET_HOST_TO_NET_32(0x7F000003));
    if (!stranger.bound || !other.bound)
    {
        printf("test_coordinator: no 127.0.0.2 and .3 here, probes not tested\n");
        delete t;
        return;
    }
    net::Listing listing;
    listing.Start(t, "http://127.0.0.1:" + std::to_string(coord.port));
    std::vector<uint8_t> probe;
    Header(probe, kProbe);
    probe.resize(kProbeSize, 7);
    for (int i = 0; i < 10; i++)
    {
        stranger.Send(port, probe);
    }
    other.Send(port, probe);
    for (int i = 0; i < 10; i++)
    {
        prober.Send(port, probe);
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (std::chrono::steady_clock::now() < end)
    {
        net::TransportEvent e;
        while (t->Poll(e))
        {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    auto replies = [](Udp& u) {
        int n = 0;
        for (auto& d : u.Receive())
        {
            n += Type(d.first.data(), d.first.size()) == kProbeReply;
        }
        return n;
    };
    CHECK(replies(stranger) == 4 && replies(other) == 1 && replies(prober) == 10);
    delete t;
}

// A third party connecting to a client's socket gets no connection, and nothing it sends reaches the client. The
// client joins through a relay, so its port is known
void TestForeignPeers()
{
    std::string error;
    net::Transport* host = NULL;
    uint16_t hostPort = 27960;
    for (; hostPort < 27990 && !host; hostPort++)
    {
        host = net::CreateServerTransport(hostPort, 8, &error);
    }
    hostPort--;
    CHECK(host);
    Udp relay;
    net::Transport* client = net::CreateClientTransport("127.0.0.1", relay.port, &error);
    CHECK(client);
    uint16_t clientPort = 0;
    bool joined = false, foreign = false, attackerConnected = false;
    ENetHost* attacker = NULL;
    ENetPeer* ap = NULL;
    for (int i = 0; i < 3000 && !(attacker && i > 1500); i++)
    {
        for (auto& d : relay.Receive())
        {
            clientPort = d.second == hostPort ? clientPort : d.second;
            relay.Send(d.second == hostPort ? clientPort : hostPort, d.first);
        }
        net::TransportEvent e;
        while (host->Poll(e))
        {
        }
        while (client->Poll(e))
        {
            joined |= e.type == net::TransportEvent::kConnect && e.peer == 0;
            foreign |= e.peer != 0;
        }
        if (joined && !attacker)
        {
            attacker = enet_host_create(NULL, 1, 2, 0, 0);
            ENetAddress a;
            a.host = kLoopback;
            a.port = clientPort;
            ap = enet_host_connect(attacker, &a, 2, 0);
        }
        ENetEvent ev;
        while (attacker && enet_host_service(attacker, &ev, 0) > 0)
        {
            if (ev.type == ENET_EVENT_TYPE_CONNECT)
            {
                attackerConnected = true;
                uint8_t msg[8] = {0x42};
                enet_peer_send(ap, 1, enet_packet_create(msg, sizeof(msg), ENET_PACKET_FLAG_RELIABLE));
                enet_host_flush(attacker);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(joined && attacker && !foreign && !attackerConnected);
    enet_host_destroy(attacker);
    delete client;
    delete host;
}

// The coordinator's golden vectors (testdata/coordinator_wire.txt, from the fixed inputs of the coordinator's
// test/wire.test.ts, repeated here): what the game builds is what the coordinator reads, and the other way round
void TestGolden()
{
    std::ifstream file(NET_TESTDATA "/coordinator_wire.txt");
    CHECK(file);
    std::map<std::string, std::string> golden;
    for (std::string line; std::getline(file, line);)
    {
        std::istringstream words(line);
        std::string name, hex;
        if (line[0] != '#' && words >> name >> hex)
        {
            golden[name] = hex;
        }
    }
    auto bytes = [&](const char* name) {
        std::vector<uint8_t> b;
        const std::string& hex = golden[name];
        for (size_t i = 0; i + 1 < hex.size(); i += 2)
        {
            b.push_back((uint8_t)strtoul(hex.substr(i, 2).c_str(), NULL, 16));
        }
        CHECK(!b.empty());
        return b;
    };
    const uint8_t cookie[8] = {11, 12, 13, 14, 15, 16, 17, 18};
    const uint8_t token[8] = {31, 32, 33, 34, 35, 36, 37, 38};
    net::ListingInfo info;
    info.name = "Sunday game";
    info.map = "downtown-6p";
    info.build = "v0.9.0-abc1234";
    info.players = 3;
    info.max = 6;
    info.gameType = 1;
    info.hidden = true;
    info.password = true;
    CHECK(net::HeartbeatMessage(0x04030201, 27920, info, cookie) == bytes("heartbeat"));
    info.password = false; // the golden info has no password: one has its flag bit
    std::vector<uint8_t> b = net::InfoMessage(0x0C0B0A09, info);
    CHECK(Hex(b.data(), b.size()) == golden["info"]);
    uint32_t nonce;
    net::ListingInfo read;
    CHECK(net::ParseInfo(b.data(), b.size(), &nonce, &read) && nonce == 0x0C0B0A09 && read.name == info.name && read.build == info.build);
    CHECK(!read.password);
    info.password = true;
    b = net::InfoMessage(0x0C0B0A09, info);
    CHECK(net::ParseInfo(b.data(), b.size(), &nonce, &read) && read.password);

    Ack ack;
    b = bytes("ack");
    CHECK(ParseAck(b.data(), b.size(), &ack) && ack.nonce == 0x04030201 && ack.reachable && !ack.listed && ack.interval == 10);
    CHECK(!memcmp(ack.token, token, 8) && Same(ack.address, Address("203.0.113.5", 27920)));
    uint8_t c[8];
    b = bytes("cookie");
    CHECK(ParseCookie(b.data(), b.size(), &nonce, c) && nonce == 0x04030201 && !memcmp(c, cookie, 8));
}

} // namespace

// GTA2_COORDINATOR: a URL, a bare host[:port], off or unset; the heartbeats' port is the URL's, else 27900
void SetCoordinator(const char* value)
{
#if defined(_WIN32)
    _putenv_s("GTA2_COORDINATOR", value ? value : "");
#else
    value ? setenv("GTA2_COORDINATOR", value, 1) : unsetenv("GTA2_COORDINATOR");
#endif
}

void CheckUrl(const char* env, const char* url, const char* host, uint16_t port)
{
    SetCoordinator(env);
    CHECK(net::CoordinatorUrl() == url);
    std::string h;
    uint16_t p = 0;
    net::ParseCoordinatorUrl(url, &h, &p);
    CHECK(h == host && p == port);
}

void TestCoordinatorUrl()
{
    CheckUrl(NULL, "https://playreg2.duckdns.org", "playreg2.duckdns.org", 27900);
    CheckUrl("", "https://playreg2.duckdns.org", "playreg2.duckdns.org", 27900);
    CheckUrl("https://coordinator.example.org", "https://coordinator.example.org", "coordinator.example.org", 27900);
    CheckUrl("https://coordinator.example.org/", "https://coordinator.example.org/", "coordinator.example.org", 27900);
    CheckUrl("http://127.0.0.1:5000", "http://127.0.0.1:5000", "127.0.0.1", 5000);
    CheckUrl("http://host:8080/list/", "http://host:8080/list/", "host", 8080);
    CheckUrl("100.64.0.1", "http://100.64.0.1", "100.64.0.1", 27900);
    CheckUrl("localhost:1234", "http://localhost:1234", "localhost", 1234);
    SetCoordinator("off");
    CHECK(net::CoordinatorUrl().empty());
    SetCoordinator(NULL);
}

int main()
{
    CHECK(enet_initialize() == 0);
    TestCoordinatorUrl();
    TestGolden();
    TestReachability();
    TestGoodbye();
    TestForeignPeers();
    TestProbes();
    printf("test_coordinator: ok\n");
    return 0;
}
