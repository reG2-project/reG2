// port/net coordinator wire test (ctest): a server's listing (session/listing.cpp) against a fake coordinator, both on
// the loopback, and the punch transport's side of the wire.
#include "check.hpp"
#include "../session/coordinator_wire.hpp"
#include "../session/listing.hpp"
#include "../transport/transport.hpp"
#include <enet/enet.h>
#include <chrono>
#include <fstream>
#include <map>
#include <sstream>
#include <memory>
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

// A plain UDP socket on the loopback, standing for the coordinator, a joiner or a victim
struct Udp
{
    ENetSocket s;
    uint16_t port;

    Udp()
    {
        s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        ENetAddress a;
        a.host = kLoopback;
        a.port = 0;
        enet_socket_bind(s, &a);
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
        listing.Start(t, "127.0.0.1:" + std::to_string(coord.port));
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

std::vector<uint8_t> AckMessage(uint32_t nonce, const char* code, const uint8_t token[8])
{
    std::vector<uint8_t> b;
    Header(b, kAck);
    Put32(b, nonce);
    PutBytes(b, code, kCodeSize);
    b.push_back(1);
    b.push_back(10);
    PutBytes(b, token, 8);
    const uint8_t proof[8] = {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7};
    PutBytes(b, proof, 8);
    return b;
}

// The heartbeat the listing sends first gets an ack: the server is listed with <token>; its port back
uint16_t List(Server& server, Udp& coord, const uint8_t token[8])
{
    for (int i = 0; i < 200; i++)
    {
        server.Run(5);
        for (auto& d : coord.Receive())
        {
            if (Type(d.first.data(), d.first.size()) == kHeartbeat)
            {
                coord.Send(d.second, AckMessage(Get32(d.first.data() + 6), "K7Q2MX", token));
                server.Run(20);
                return d.second;
            }
        }
    }
    CHECK(!"no heartbeat");
    return 0;
}

std::vector<uint8_t> PunchTo(uint16_t joiner, const std::vector<net::RawAddress>& lan, uint32_t seq, const uint8_t token[8])
{
    std::vector<uint8_t> b;
    Header(b, kPunchTo);
    PutAddress(b, net::RawAddress{kLoopback, joiner});
    b.push_back((uint8_t)lan.size());
    for (const net::RawAddress& a : lan)
    {
        PutAddress(b, a);
    }
    Put32(b, seq);
    uint8_t mac[64];
    crypto_sha512_hmac(mac, token, 8, b.data(), b.size());
    PutBytes(b, mac, 8);
    return b;
}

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

void TestHmac()
{
    uint8_t out[64];
    // RFC 4231, test cases 1, 2 and 6 (a key longer than a block)
    uint8_t key[131];
    memset(key, 0x0b, 20);
    crypto_sha512_hmac(out, key, 20, (const uint8_t*)"Hi There", 8);
    CHECK(Hex(out, 64) == "87aa7cdea5ef619d4ff0b4241a1d6cb02379f4e2ce4ec2787ad0b30545e17cdedaa833b7d6b8a702038b274eaea3f4e4be9d914eeb61f1702e696c203a126854");
    crypto_sha512_hmac(out, (const uint8_t*)"Jefe", 4, (const uint8_t*)"what do ya want for nothing?", 28);
    CHECK(Hex(out, 64) == "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea2505549758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737");
    memset(key, 0xaa, sizeof(key));
    const char* text = "Test Using Larger Than Block-Size Key - Hash Key First";
    crypto_sha512_hmac(out, key, sizeof(key), (const uint8_t*)text, strlen(text));
    CHECK(Hex(out, 64) == "80b24263c7c1a3ebb71493c1dd7be8b49b46d1f41b4aeec1121b013783f8f3526b56d037e05f2598bd0fd2215d6a1e5295e64f73f63f0aec8b915a985d786598");
}

// A punch-to is taken only with the MAC of the listing's token, once: one spoofed from the coordinator's address
// makes no punches (port/net/coordinator/README.md, "Hole punching")
void TestPunchToAuthenticated()
{
    Udp coord, joiner, victim;
    Server server(coord);
    const uint8_t token[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint16_t serverPort = List(server, coord, token);
    auto punches = [&](Udp& u) {
        server.Run(400);
        int n = 0;
        for (auto& d : u.Receive())
        {
            n += Type(d.first.data(), d.first.size()) == kPunch;
        }
        return n;
    };
    // Spoofed: no MAC, a wrong token's, the right one's with the LAN entry changed
    const uint8_t wrong[8] = {8, 7, 6, 5, 4, 3, 2, 1};
    std::vector<uint8_t> noMac = PunchTo(victim.port, {}, 1, token);
    noMac.resize(noMac.size() - 8);
    coord.Send(serverPort, noMac);
    coord.Send(serverPort, PunchTo(victim.port, {}, 1, wrong));
    std::vector<uint8_t> changed = PunchTo(joiner.port, {net::RawAddress{kLoopback, joiner.port}}, 1, token);
    changed[12 + 4] ^= 1;
    coord.Send(serverPort, changed);
    CHECK(punches(victim) == 0);
    // The coordinator's: punched; again (a replay): ignored
    const std::vector<uint8_t> real = PunchTo(joiner.port, {}, 1, token);
    coord.Send(serverPort, real);
    CHECK(punches(joiner) > 0);
    server.Run(3200);
    joiner.Receive();
    coord.Send(serverPort, real);
    CHECK(punches(joiner) == 0);
    // A LAN entry is punched only on a LAN's addresses: the loopback, standing for a public address, isn't
    coord.Send(serverPort, PunchTo(joiner.port, {net::RawAddress{kLoopback, victim.port}}, 2, token));
    CHECK(punches(joiner) > 0 && punches(victim) == 0);
}

// The heartbeats after an ack name its code with its proof, and are never shorter than an ack
void TestProofEchoed()
{
    Udp coord;
    Server server(coord);
    const uint8_t token[8] = {1};
    List(server, coord, token);
    server.listing.SetPublicPort(1234); // a heartbeat at once
    for (int i = 0; i < 100; i++)
    {
        server.Run(5);
        for (auto& d : coord.Receive())
        {
            const std::vector<uint8_t>& b = d.first;
            if (Type(b.data(), b.size()) == kHeartbeat)
            {
                CHECK(b.size() >= kAckSize);
                const std::string tail((const char*)b.data() + b.size() - 14, 14);
                CHECK(tail == std::string("K7Q2MX\xA0\xA1\xA2\xA3\xA4\xA5\xA6\xA7"));
                return;
            }
        }
    }
    CHECK(!"no heartbeat after the public port changed");
}

// An ack whose code isn't one of the coordinator's alphabet is dropped: its bytes are printed and shown
void TestAckCode()
{
    Udp coord;
    Server server(coord);
    for (int i = 0; i < 200; i++)
    {
        server.Run(5);
        for (auto& d : coord.Receive())
        {
            if (Type(d.first.data(), d.first.size()) == kHeartbeat)
            {
                const uint8_t token[8] = {1};
                coord.Send(d.second, AckMessage(Get32(d.first.data() + 6), "K7\x1b[2J", token));
                coord.Send(d.second, AckMessage(Get32(d.first.data() + 6), "K7Q2M0", token));
                server.Run(50);
                server.listing.Goodbye();
                for (auto& g : coord.Receive())
                {
                    CHECK(Type(g.first.data(), g.first.size()) != kGoodbye); // sent only once acked
                }
                return;
            }
        }
    }
    CHECK(!"no heartbeat");
}

// One IP has two punch targets at most: a third port of it takes the oldest one's place
void TestPunchTargetsPerIP()
{
    Udp coord, a, b, c;
    Server server(coord);
    const uint8_t token[8] = {1};
    const uint16_t serverPort = List(server, coord, token);
    uint32_t seq = 0;
    for (Udp* u : {&a, &b, &c})
    {
        coord.Send(serverPort, PunchTo(u->port, {}, ++seq, token));
        server.Run(20);
    }
    server.Run(400);
    a.Receive();
    server.Run(400);
    CHECK(a.Receive().empty() && !b.Receive().empty() && !c.Receive().empty());
}

// A third party connecting to a joiner's punch socket gets no connection, and nothing it sends reaches the client:
// once a try won, the transport has one peer, its server (a plain client transport has no free peer for it anyway)
void TestPunchForeignPeers()
{
    Udp coord, serverCoord;
    Server server(serverCoord);
    const uint8_t token[8] = {1};
    const uint16_t serverPort = List(server, serverCoord, token);
    std::string error;
    net::Transport* client = net::CreatePunchTransport("127.0.0.1", coord.port, "K7Q2MX", &error);
    CHECK(client);
    uint16_t clientPort = 0;
    bool joined = false, foreign = false, attackerConnected = false;
    ENetHost* attacker = NULL;
    ENetPeer* ap = NULL;
    for (int i = 0; i < 3000 && !(attacker && i > 1500); i++)
    {
        for (auto& d : coord.Receive())
        {
            const std::vector<uint8_t>& b = d.first;
            if (Type(b.data(), b.size()) == kPunchAsk)
            {
                clientPort = d.second;
                std::vector<uint8_t> r;
                Header(r, kPunchReply);
                Put32(r, Get32(b.data() + 6));
                r.push_back(0);
                PutAddress(r, net::RawAddress{kLoopback, serverPort});
                r.push_back(0);
                coord.Send(d.second, r);
            }
        }
        server.Run(1);
        net::TransportEvent e;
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

// The coordinator's golden vectors (testdata/coordinator_wire.txt, from the fixed inputs of the coordinator's
// golden_test.go, repeated here): what the game builds is what Go reads, and the other way round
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
    const uint8_t cookie[8] = {11, 12, 13, 14, 15, 16, 17, 18}, proof[8] = {21, 22, 23, 24, 25, 26, 27, 28};
    const uint8_t token[8] = {31, 32, 33, 34, 35, 36, 37, 38};
    net::ListingInfo info;
    info.name = "Sunday game";
    info.map = "downtown-6p";
    info.build = "v0.9.0-abc1234";
    info.players = 3;
    info.max = 6;
    info.gameType = 1;
    info.unlisted = true;
    CHECK(net::HeartbeatMessage(0x04030201, 27920, info, cookie, Address("192.168.1.20", 27920), "K7Q2MX", proof) == bytes("heartbeat"));
    CHECK(PunchAskMessage(0x08070605, "K7Q2MX", cookie, Address("10.0.0.5", 4000)) == bytes("punchask"));
    CHECK(Hex((const uint8_t*)net::wire::kCodeAlphabet, strlen(net::wire::kCodeAlphabet)) == golden["alphabet"]); // the codes' letters
    std::vector<uint8_t> b = net::InfoMessage(0x0C0B0A09, info);
    CHECK(Hex(b.data(), b.size()) == golden["info"]);
    uint32_t nonce;
    net::ListingInfo read;
    CHECK(net::ParseInfo(b.data(), b.size(), &nonce, &read) && nonce == 0x0C0B0A09 && read.name == info.name && read.build == info.build);

    Ack ack;
    b = bytes("ack");
    CHECK(ParseAck(b.data(), b.size(), &ack) && ack.nonce == 0x04030201 && ack.code == "K7Q2MX" && ack.reachable && ack.interval == 10);
    CHECK(!memcmp(ack.token, token, 8) && !memcmp(ack.proof, proof, 8));
    uint8_t c[8];
    b = bytes("cookie");
    CHECK(ParseCookie(b.data(), b.size(), &nonce, c) && nonce == 0x04030201 && !memcmp(c, cookie, 8));
    PunchReply reply;
    b = bytes("punchreply");
    CHECK(ParsePunchReply(b.data(), b.size(), &reply) && reply.nonce == 0x08070605 && reply.status == 0);
    CHECK(Same(reply.host, Address("203.0.113.5", 27920)) && reply.lan.size() == 1 && Same(reply.lan[0], Address("192.168.1.20", 27920)));
    std::vector<net::RawAddress> to;
    uint32_t seq;
    b = bytes("punchto");
    CHECK(ParsePunchTo(b.data(), b.size(), token, 0, &to, &seq) && seq == 1 && to.size() == 2);
    CHECK(Same(to[0], Address("198.51.100.7", 40000)) && Same(to[1], Address("10.0.0.5", 4000)));
    CHECK(!ParsePunchTo(b.data(), b.size(), token, 1, &to, &seq) && !ParsePunchTo(b.data(), b.size(), proof, 0, &to, &seq));
}

void TestPrivate()
{
    const char* yes[] = {"10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.20", "100.64.0.1", "100.127.255.255", "169.254.3.4"};
    const char* no[] = {"127.0.0.1", "172.32.0.1", "172.15.0.1", "192.169.0.1", "100.128.0.1", "100.63.0.1", "8.8.8.8", "0.0.0.0"};
    for (const char* a : yes)
    {
        ENetAddress e;
        enet_address_set_host_ip(&e, a);
        CHECK(IsPrivate(e.host));
    }
    for (const char* a : no)
    {
        ENetAddress e;
        enet_address_set_host_ip(&e, a);
        CHECK(!IsPrivate(e.host));
    }
}
} // namespace

int main()
{
    CHECK(enet_initialize() == 0);
    TestHmac();
    TestGolden();
    TestPrivate();
    TestPunchToAuthenticated();
    TestProofEchoed();
    TestAckCode();
    TestPunchTargetsPerIP();
    TestPunchForeignPeers();
    printf("test_coordinator: ok\n");
    return 0;
}
