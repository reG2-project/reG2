// port/net transport over ENet 1.3.18 (port/3rdParty/enet), with the settings the probe found (port/docs/netcode.md,
// "Wire format"): the link's MTU (--mtu), two channels (unreliable and reliable never mixed), no packet throttle, a flush per
// tick, and unreliable packets capped at MaxPayload() so ENet never fragments them.
#include "transport.hpp"
#include "../core/player_limit.hpp"
#include "../core/protocol.hpp"
#include "../session/coordinator_wire.hpp"
#include <enet/enet.h>
#include <enet/time.h>
#include <algorithm>
#include <random>
#include <string.h>
#include <unordered_map>

namespace
{
using namespace net::wire;
bool gInitialised;
const int kPunchAsks = 6; // a request every kPunchAskMs, then the coordinator is taken as unreachable
const enet_uint32 kPunchAskMs = 500;
const enet_uint32 kPunchAgainMs = 2100; // the host asked to punch again, while connecting (the coordinator: once per 2 s)
const enet_uint32 kTryResendMs = 500; // a try's connect resent at least this often
const enet_uint32 kPunchGiveUpMs = 9000; // after the coordinator's reply
const enet_uint32 kJoinTimeoutMs = 12000; // past Client's welcome wait, so that its message is the one given
class EnetTransport;
std::unordered_map<ENetHost*, EnetTransport*> gTransports; // the intercept's way back to its host's transport

bool Init(std::string* error)
{
    if (!gInitialised && enet_initialize() != 0)
    {
        *error = "enet_initialize failed";
        return false;
    }
    gInitialised = true;
    return true;
}

class EnetTransport : public net::Transport
{
  public:
    explicit EnetTransport(ENetHost* host) : mHost(host)
    {
        mHost->mtu = (enet_uint32)(net::LinkMtu() - 28); // UDP's payload: the link's IP packets less IP and UDP
        gTransports[mHost] = this;
    }
    ~EnetTransport() override
    {
        if (mPunch == kConnecting)
        {
            PunchDone(false); // given up while connecting
        }
        gTransports.erase(mHost);
        for (size_t i = 0; i < mPeers.size(); i++)
        {
            if (mPeers[i])
            {
                enet_peer_disconnect_now(mPeers[i], 0);
            }
        }
        enet_host_destroy(mHost);
    }

    bool Poll(net::TransportEvent& event) override
    {
        return Wait(event, 0);
    }

    bool Wait(net::TransportEvent& event, int ms) override
    {
        if (mPunch != kNoPunch)
        {
            Punch();
        }
        if (mFailed)
        {
            mFailed = false;
            event.data.clear();
            event.type = net::TransportEvent::kDisconnect;
            event.peer = 0;
            return true;
        }
        ENetEvent e;
        for (int wait = mPunch != kNoPunch ? 0 : ms; enet_host_service(mHost, &e, (enet_uint32)wait) > 0; wait = 0)
        {
            event.data.clear();
            switch (e.type)
            {
                case ENET_EVENT_TYPE_CONNECT:
                    if (mPunch == kConnecting && !Won(e.peer))
                    {
                        continue;
                    }
                    if (mClient && e.peer != mPending)
                    {
                        enet_peer_reset(e.peer); // someone else's connect to our socket
                        continue;
                    }
                    Configure(e.peer);
                    if (mClient)
                    {
                        // Until the server's first reliable message (a welcome or refusal): ENet's 5 s, counted from
                        // the connect's resends, would end a join before Client's welcome wait
                        enet_peer_timeout(e.peer, 0, kJoinTimeoutMs, kJoinTimeoutMs);
                        e.peer->earliestTimeout = 0;
                        mJoining = true;
                    }
                    event.type = net::TransportEvent::kConnect;
                    event.peer = Add(e.peer);
                    return true;
                case ENET_EVENT_TYPE_DISCONNECT:
                    if (mPunch == kConnecting || (mClient && e.peer != mPending))
                    {
                        continue; // a try ENet gave up on (Punch gives up at its deadline), or not our server
                    }
                    event.type = net::TransportEvent::kDisconnect;
                    event.peer = Remove(e.peer);
                    return true;
                case ENET_EVENT_TYPE_RECEIVE:
                    if (mClient && e.peer != mPending)
                    {
                        enet_packet_destroy(e.packet);
                        continue;
                    }
                    if (mJoining && e.channelID == net::kChannelReliable)
                    {
                        mJoining = false;
                        Configure(e.peer, false);
                    }
                    event.type = net::TransportEvent::kReceive;
                    event.peer = (uint32_t)(uintptr_t)e.peer->data - 1;
                    event.channel = e.channelID;
                    event.data.assign(e.packet->data, e.packet->data + e.packet->dataLength);
                    enet_packet_destroy(e.packet);
                    return true;
                default:
                    break;
            }
        }
        return false;
    }

    bool Send(uint32_t peer, uint8_t channel, const void* data, size_t size, bool reliable) override
    {
        if (peer >= mPeers.size() || !mPeers[peer] || (!reliable && size > net::MaxPayload()))
        {
            return false;
        }
        ENetPacket* p = enet_packet_create(data, size, reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        if (enet_peer_send(mPeers[peer], channel, p) != 0)
        {
            enet_packet_destroy(p);
            return false;
        }
        return true;
    }

    void Flush() override
    {
        enet_host_flush(mHost);
    }

    void Disconnect(uint32_t peer) override
    {
        if (peer < mPeers.size() && mPeers[peer])
        {
            enet_peer_disconnect_later(mPeers[peer], 0);
        }
    }

    uint32_t RoundTripMs(uint32_t peer) const override
    {
        return peer < mPeers.size() && mPeers[peer] ? mPeers[peer]->roundTripTime : 0;
    }

    void SetRawHandler(const net::RawHandler& handler) override
    {
        mRaw = handler;
    }

    void SendRaw(const net::RawAddress& to, const void* data, size_t size) override
    {
        ENetAddress address;
        address.host = to.host;
        address.port = to.port;
        ENetBuffer buffer;
        buffer.data = (void*)data;
        buffer.dataLength = size;
        enet_socket_send(mHost->socket, &address, &buffer, 1);
    }

    // A client's: ENet's datagram comes from none of the addresses it connects to. A client host takes no
    // connection, and a third party's would otherwise take one of its peers
    bool Foreign() const
    {
        if (!mClient)
        {
            return false;
        }
        const ENetAddress& from = mHost->receivedAddress;
        auto same = [&](const ENetAddress& a) { return a.host == from.host && a.port == from.port; };
        return !(mPending && same(mPending->address)) && std::none_of(mTargets.begin(), mTargets.end(), same);
    }

    // A datagram ENet received, before it reads it: true if it was a raw one, taken by the handler
    bool TakeRaw()
    {
        if (mHost->receivedDataLength < sizeof(net::kRawMagic) || memcmp(mHost->receivedData, net::kRawMagic, sizeof(net::kRawMagic)) != 0)
        {
            return false;
        }
        if (mPunchCode.size() && mHost->receivedAddress.host == mCoordinator.host && mHost->receivedAddress.port == mCoordinator.port)
        {
            PunchReply(mHost->receivedData, mHost->receivedDataLength);
        }
        else if (mRaw)
        {
            net::RawAddress from;
            from.host = mHost->receivedAddress.host;
            from.port = mHost->receivedAddress.port;
            mRaw(mHost->receivedData, mHost->receivedDataLength, from);
        }
        return true;
    }

    // A client's connection attempt: its peer becomes 0 once connected
    void Connecting(ENetPeer* peer)
    {
        mClient = true;
        mPending = peer;
        enet_peer_timeout(peer, 0, 5000, 10000); // the attempt too: give up after 5-10 s, not ENet's 30 (the throttle
                                                 // setting is a message to the peer: only once connected)
    }

    std::string FailReason() const override
    {
        return mFailReason;
    }

    void StartPunch(const ENetAddress& coordinator, const std::string& code)
    {
        mClient = true;
        mCoordinator = coordinator;
        mPunchCode = code;
        mPunchNonce = std::random_device()();
        mPunch = kAsking;
        mLan.host = net::LocalAddressToward(net::RawAddress{coordinator.host, coordinator.port});
        mNextAskMs = enet_time_get();
    }

  private:
    // Asks the coordinator, then connects to the host's addresses, again when due, or gives up
    void Punch()
    {
        const enet_uint32 now = enet_time_get();
        if (mPunch == kAsking && (int32_t)(now - mNextAskMs) >= 0)
        {
            if (mAsks == kPunchAsks)
            {
                mPunch = kNoPunch;
                mFailed = true;
                mFailReason = "Couldn't reach the server list to open a path to this host.";
                return;
            }
            Ask();
            mAsks++;
            mNextAskMs = now + kPunchAskMs;
        }
        else if (mPunch == kConnecting && (int32_t)(now - mGiveUpMs) >= 0)
        {
            PunchDone(false);
            StopTries(NULL);
            mPunch = kNoPunch;
            mFailed = true;
        }
        else if (mPunch == kConnecting && (int32_t)(now - mNextAskMs) >= 0)
        {
            Ask(); // the coordinator has the host punch again
            mNextAskMs = now + kPunchAgainMs;
        }
        if (mPunch == kConnecting)
        {
            PaceTries();
        }
    }

    // ENet doubles a connect's resend interval: capped, so that it still goes out after a lost punch-to delays the
    // host's punches by seconds
    void PaceTries()
    {
        for (ENetPeer* peer : mTries)
        {
            for (ENetListIterator i = enet_list_begin(&peer->sentReliableCommands); i != enet_list_end(&peer->sentReliableCommands);
                 i = enet_list_next(i))
            {
                ENetOutgoingCommand* c = (ENetOutgoingCommand*)i;
                if (c->roundTripTimeout > kTryResendMs)
                {
                    c->roundTripTimeout = kTryResendMs;
                    if (ENET_TIME_LESS(c->sentTime + kTryResendMs, peer->nextTimeout))
                    {
                        peer->nextTimeout = c->sentTime + kTryResendMs;
                    }
                }
            }
        }
    }

    void Ask()
    {
        // Our LAN address, which the host punches too when it shares our public IP (its firewall then lets us in). The
        // socket has its port once it has sent: from the second request on, the one with the coordinator's cookie
        ENetAddress bound;
        mLan.port = mLan.port ? mLan.port : enet_socket_get_address(mHost->socket, &bound) == 0 ? bound.port : 0;
        const std::vector<uint8_t> b = PunchAskMessage(mPunchNonce, mPunchCode, mPunchCookie, net::RawAddress{mLan.host, mLan.port});
        SendRaw(net::RawAddress{mCoordinator.host, mCoordinator.port}, b.data(), b.size());
    }

    // A connect to each of the host's addresses at once, kept until one connects or we give up: a new one would
    // leave the host a half-open peer, and it takes few from one IP. ENet resends from 100 ms (not its 500),
    // doubling up to kTryResendMs (PaceTries): about 20 sends in 9 s
    void Try()
    {
        for (const ENetAddress& to : mTargets)
        {
            ENetPeer* peer = enet_host_connect(mHost, &to, net::kChannelCount, 0);
            if (peer)
            {
                peer->roundTripTime = 100;
                peer->roundTripTimeVariance = 0;
                enet_peer_timeout(peer, 0, kPunchGiveUpMs, kPunchGiveUpMs);
                mTries.push_back(peer);
            }
        }
    }

    void StopTries(ENetPeer* keep)
    {
        for (ENetPeer* peer : mTries)
        {
            if (peer != keep)
            {
                enet_peer_reset(peer);
            }
        }
        mTries.clear();
    }

    // A try connected: the first is the connection, the others go
    bool Won(ENetPeer* peer)
    {
        if (std::find(mTries.begin(), mTries.end(), peer) == mTries.end())
        {
            enet_peer_reset(peer);
            return false;
        }
        StopTries(peer);
        mTargets.clear();
        mPunch = kNoPunch;
        mPending = peer;
        PunchDone(true);
        return true;
    }

    void PunchReply(const uint8_t* data, size_t size)
    {
        uint32_t nonce;
        uint8_t cookie[8];
        net::wire::PunchReply reply;
        if (mPunch != kNoPunch && ParseCookie(data, size, &nonce, cookie) && nonce == mPunchNonce)
        {
            // The coordinator wants its cookie for our address first (its README, "The cookie"): asked again at once,
            // once per new cookie
            if (memcmp(mPunchCookie, cookie, sizeof(mPunchCookie)) != 0)
            {
                memcpy(mPunchCookie, cookie, sizeof(mPunchCookie));
                Ask();
            }
            return;
        }
        if (mPunch != kAsking || !ParsePunchReply(data, size, &reply) || reply.nonce != mPunchNonce)
        {
            return;
        }
        if (reply.status != 0)
        {
            mPunch = kNoPunch;
            mFailReason = reply.status == 1 ? "No game has this code any more." : "This game's host has no IPv4 address.";
            mFailed = true;
            return;
        }
        // The host's addresses on its LAN first (sent when we share its public IP: its router may not loop back),
        // then its public one
        mTargets.clear();
        reply.lan.push_back(reply.host);
        for (const net::RawAddress& a : reply.lan)
        {
            ENetAddress to;
            to.host = a.host;
            to.port = a.port;
            mTargets.push_back(to);
        }
        mPunch = kConnecting;
        const enet_uint32 now = enet_time_get();
        mGiveUpMs = now + kPunchGiveUpMs;
        mNextAskMs = now + kPunchAgainMs;
        Try();
        mFailReason = "Couldn't connect to this host: its router and yours both block the connection. Try a dedicated server.";
    }

    // The coordinator counts the punches that worked and the ones that didn't
    void PunchDone(bool connected)
    {
        if (mPunchCode.empty())
        {
            return;
        }
        std::vector<uint8_t> b;
        Header(b, kPunchDone);
        PutBytes(b, mPunchCode.data(), kCodeSize);
        b.push_back(connected);
        SendRaw(net::RawAddress{mCoordinator.host, mCoordinator.port}, b.data(), b.size());
        mPunchCode.clear();
    }

    void Configure(ENetPeer* peer, bool throttle = true)
    {
        if (throttle)
        {
            enet_peer_throttle_configure(peer, 5000, ENET_PEER_PACKET_THROTTLE_SCALE, 0); // never drop unreliable sends
        }
        enet_peer_timeout(peer, 0, 5000, 10000);
    }

    uint32_t Add(ENetPeer* peer)
    {
        uint32_t id = 0;
        while (id < mPeers.size() && mPeers[id])
        {
            id++;
        }
        if (id == mPeers.size())
        {
            mPeers.push_back(NULL);
        }
        mPeers[id] = peer;
        peer->data = (void*)(uintptr_t)(id + 1);
        return id;
    }

    uint32_t Remove(ENetPeer* peer)
    {
        const uint32_t id = (uint32_t)(uintptr_t)peer->data - 1; // data is id + 1; 0: never connected
        if (peer->data && id < mPeers.size() && mPeers[id] == peer)
        {
            mPeers[id] = NULL;
        }
        peer->data = NULL;
        return peer == mPending ? 0 : id;
    }

    ENetHost* mHost;
    net::RawHandler mRaw;
    bool mClient = false; // one server: CreateClientTransport's or CreatePunchTransport's
    ENetPeer* mPending = NULL; // a client's server, once chosen
    std::vector<ENetPeer*> mPeers;
    ENetAddress mCoordinator = {};
    std::string mPunchCode, mFailReason; // the code while its punch's outcome isn't sent
    uint32_t mPunchNonce = 0;
    uint8_t mPunchCookie[8] = {};
    ENetAddress mLan = {}; // host 0: unknown
    enum
    {
        kNoPunch,
        kAsking, // the coordinator
        kConnecting, // to the host's addresses
    } mPunch = kNoPunch;
    bool mFailed = false; // a kDisconnect to give
    bool mJoining = false; // a client's: connected, no reliable message received yet
    int mAsks = 0;
    enet_uint32 mNextAskMs = 0, mGiveUpMs = 0;
    std::vector<ENetAddress> mTargets;
    std::vector<ENetPeer*> mTries;
};
} // namespace

namespace
{
// ENet's defaults take 32 MB packets and 32 MB waiting per peer: a message here is at most a few kB (a welcome, a
// snapshot's parts), so a peer sending more is refused before it costs memory
void Limit(ENetHost* host)
{
    host->maximumPacketSize = net::kMaxPacket;
    host->maximumWaitingData = 4 * net::kMaxPacket;
}

// One IP's peers on a server: a household of six behind one router (the original game's most players), or half the
// players and one; a server has at least two such shares and two more peers, so it takes three IPs to fill
const size_t kPeersPerIP = std::max(6, net::kMaxPlayers / 2 + 1);

// Before ENet reads a packet: a raw one is the transport's (SetRawHandler); one IP gets kPeersPerIP, the loopback any
// number
int ENET_CALLBACK PeersPerAddress(ENetHost* host, ENetEvent*)
{
    auto t = gTransports.find(host);
    if (t != gTransports.end() && (t->second->TakeRaw() || t->second->Foreign()))
    {
        return 1; // intercepted: ENet drops it
    }
    const bool loopback = ENET_NET_TO_HOST_32(host->receivedAddress.host) >> 24 == 127;
    host->duplicatePeers = loopback ? ENET_PROTOCOL_MAXIMUM_PEER_ID : kPeersPerIP;
    return 0; // not intercepted: ENet goes on with the packet
}
} // namespace

uint32_t net::LocalAddressToward(const RawAddress& to)
{
    ENetAddress address, local;
    address.host = to.host;
    address.port = to.port;
    uint32_t host = 0;
    const ENetSocket probe = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (probe != ENET_SOCKET_NULL && enet_socket_connect(probe, &address) == 0 && enet_socket_get_address(probe, &local) == 0 &&
        ENET_NET_TO_HOST_32(local.host) >> 24 != 127)
    {
        host = local.host;
    }
    if (probe != ENET_SOCKET_NULL)
    {
        enet_socket_destroy(probe);
    }
    return host;
}

net::Transport* net::CreateServerTransport(uint16_t port, uint32_t maxPeers, std::string* error)
{
    if (!Init(error))
    {
        return NULL;
    }
    ENetAddress address;
    address.host = ENET_HOST_ANY;
    address.port = port;
    ENetHost* host = enet_host_create(&address, std::max<size_t>(maxPeers, 2 * kPeersPerIP + 2), kChannelCount, 0, 0);
    if (!host)
    {
        *error = "can't listen on port " + std::to_string(port);
        return NULL;
    }
    Limit(host);
    host->intercept = PeersPerAddress;
    return new EnetTransport(host);
}

namespace
{
ENetHost* CreateClientHost(size_t peers, std::string* error)
{
    if (!Init(error))
    {
        return NULL;
    }
    ENetHost* host = enet_host_create(NULL, peers, net::kChannelCount, 0, 0);
    if (!host)
    {
        *error = "can't create a client host";
        return NULL;
    }
    Limit(host);
    host->intercept = PeersPerAddress;
    return host;
}

// A name is looked up once: a lookup blocks the frame (up to the resolver's timeout while the network is down), and
// a client reconnects every 3 s during an outage (Client::Reconnect)
bool Resolve(const char* hostName, uint16_t port, ENetAddress* address, std::string* error)
{
    static std::unordered_map<std::string, enet_uint32> sResolved;
    auto known = sResolved.find(hostName);
    if (known != sResolved.end())
    {
        address->host = known->second;
    }
    else if (enet_address_set_host(address, hostName) == 0)
    {
        sResolved[hostName] = address->host;
    }
    else
    {
        *error = std::string("unknown host ") + hostName;
        return false;
    }
    address->port = port;
    return true;
}
} // namespace

net::Transport* net::CreatePunchTransport(const char* coordinatorHost, uint16_t coordinatorPort, const std::string& code, std::string* error)
{
    ENetAddress coordinator;
    ENetHost* host = CreateClientHost(1 + kLanMax, error);
    if (!host)
    {
        return NULL;
    }
    if (code.size() != kCodeSize || !Resolve(coordinatorHost, coordinatorPort, &coordinator, error))
    {
        enet_host_destroy(host);
        *error = code.size() != kCodeSize ? "a join code has 6 characters" : *error;
        return NULL;
    }
    EnetTransport* t = new EnetTransport(host);
    t->StartPunch(coordinator, code);
    return t;
}

net::Transport* net::CreateClientTransport(const char* hostName, uint16_t port, std::string* error)
{
    ENetHost* host = CreateClientHost(1, error);
    ENetAddress address;
    if (!host)
    {
        return NULL;
    }
    if (!Resolve(hostName, port, &address, error))
    {
        enet_host_destroy(host);
        return NULL;
    }
    EnetTransport* t = new EnetTransport(host);
    ENetPeer* peer = enet_host_connect(host, &address, kChannelCount, 0);
    if (!peer)
    {
        delete t;
        *error = "can't connect";
        return NULL;
    }
    t->Connecting(peer);
    return t;
}
