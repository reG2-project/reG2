// port/net transport over ENet 1.3.18 (port/3rdParty/enet), with the settings the probe found (port/docs/netcode.md,
// "Wire format"): the link's MTU (--mtu), three channels (unreliable and reliable never mixed, downloads apart), no packet throttle, a flush per
// tick, and unreliable packets capped at MaxPayload() so ENet never fragments them.
#include "transport.hpp"
#include "../core/player_limit.hpp"
#include "../core/protocol.hpp"
#include <enet/enet.h>
#include <enet/time.h>
#include <algorithm>
#include <string.h>
#include <unordered_map>

namespace
{
bool gInitialised;
const enet_uint32 kJoinTimeoutMs = 12000; // past Client's welcome wait, so that its message is the one given
const enet_uint32 kHalfOpenMs = 3000; // a server's peer whose connect isn't completed: freed after this
const size_t kPendingPerIP = 2; // a server's peers per IP not heard from yet (a client's hello follows its connect)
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
        for (ENetPeer* p = mHost->peers; p < mHost->peers + mHost->peerCount; p++)
        {
            if (p->state == ENET_PEER_STATE_ACKNOWLEDGING_CONNECT && p->timeoutMaximum != kHalfOpenMs)
            {
                enet_peer_timeout(p, 0, kHalfOpenMs, kHalfOpenMs);
            }
        }
        ENetEvent e;
        for (int wait = ms; enet_host_service(mHost, &e, (enet_uint32)wait) > 0; wait = 0)
        {
            event.data.clear();
            switch (e.type)
            {
                case ENET_EVENT_TYPE_CONNECT:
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
                    if (mClient && e.peer != mPending)
                    {
                        continue; // not our server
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
                    if (event.peer < mHeard.size())
                    {
                        mHeard[event.peer] = true;
                    }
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

    uint32_t PeerHost(uint32_t peer) const override
    {
        return peer < mPeers.size() && mPeers[peer] ? mPeers[peer]->address.host : 0;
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

    // A client's: ENet's datagram doesn't come from the server it connects to. A client host takes no connection,
    // and a third party's would otherwise take one of its peers
    bool Foreign() const
    {
        const ENetAddress& from = mHost->receivedAddress;
        return mClient && !(mPending && mPending->address.host == from.host && mPending->address.port == from.port);
    }

    // A datagram ENet received, before it reads it: true if it was a raw one, taken by the handler
    bool TakeRaw()
    {
        if (mHost->receivedDataLength < sizeof(net::kRawMagic) || memcmp(mHost->receivedData, net::kRawMagic, sizeof(net::kRawMagic)) != 0)
        {
            return false;
        }
        if (mRaw)
        {
            net::RawAddress from;
            from.host = mHost->receivedAddress.host;
            from.port = mHost->receivedAddress.port;
            mRaw(mHost->receivedData, mHost->receivedDataLength, from);
        }
        return true;
    }

    // A server's peers from <host> that it hasn't heard from yet: connecting, or connected without a message
    size_t Unheard(enet_uint32 host) const
    {
        size_t n = 0;
        for (const ENetPeer* p = mHost->peers; p < mHost->peers + mHost->peerCount; p++)
        {
            const uint32_t id = (uint32_t)(uintptr_t)p->data - 1;
            n += p->state != ENET_PEER_STATE_DISCONNECTED && p->state != ENET_PEER_STATE_ZOMBIE && p->address.host == host &&
                 !(p->data && id < mHeard.size() && mHeard[id]);
        }
        return n;
    }

    // A client's connection attempt: its peer becomes 0 once connected
    void Connecting(ENetPeer* peer)
    {
        mClient = true;
        mPending = peer;
        enet_peer_timeout(peer, 0, 5000, 10000); // the attempt too: give up after 5-10 s, not ENet's 30 (the throttle
                                                 // setting is a message to the peer: only once connected)
    }

  private:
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
        mHeard.resize(mPeers.size());
        mHeard[id] = false;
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
    bool mClient = false; // one server: CreateClientTransport's
    ENetPeer* mPending = NULL; // a client's server
    std::vector<ENetPeer*> mPeers;
    std::vector<bool> mHeard; // by id: a message came
    bool mJoining = false; // a client's: connected, no reliable message received yet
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
// players and one
const size_t kPeersPerIP = std::max(6, net::kMaxPlayers / 2 + 1);
const size_t kSparePeers = 64; // past the server's own: many IPs to hold them all, each for a few seconds

// Before ENet reads a packet: a raw one is the transport's (SetRawHandler); one IP gets kPeersPerIP, kPendingPerIP of
// them not heard from yet, the loopback any number
int ENET_CALLBACK PeersPerAddress(ENetHost* host, ENetEvent*)
{
    auto t = gTransports.find(host);
    if (t != gTransports.end() && (t->second->TakeRaw() || t->second->Foreign()))
    {
        return 1; // intercepted: ENet drops it
    }
    if (ENET_NET_TO_HOST_32(host->receivedAddress.host) >> 24 == 127)
    {
        host->duplicatePeers = ENET_PROTOCOL_MAXIMUM_PEER_ID;
    }
    else
    {
        const bool unheard = t != gTransports.end() && t->second->Unheard(host->receivedAddress.host) >= kPendingPerIP;
        host->duplicatePeers = unheard ? 0 : kPeersPerIP; // 0: no new peer
    }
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
    ENetHost* host = enet_host_create(&address, maxPeers + kSparePeers, kChannelCount, 0, 0);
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
ENetHost* CreateClientHost(std::string* error)
{
    if (!Init(error))
    {
        return NULL;
    }
    ENetHost* host = enet_host_create(NULL, 1, net::kChannelCount, 0, 0);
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

net::Transport* net::CreateClientTransport(const char* hostName, uint16_t port, std::string* error)
{
    ENetHost* host = CreateClientHost(error);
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
