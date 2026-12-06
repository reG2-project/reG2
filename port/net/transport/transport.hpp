// port/net transport (port/docs/netcode.md, "Code layout"): hosts, peers and channels, independent of the library
// underneath (enet_transport.cpp). A server host has many peers, a client host one, the server.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <functional>
#include <string>
#include <vector>

namespace net
{
struct TransportEvent
{
    enum Type
    {
        kNone,
        kConnect,
        kDisconnect,
        kReceive,
    };
    Type type = kNone;
    uint32_t peer = 0; // stable while connected; reused after a disconnect
    uint8_t channel = 0;
    std::vector<uint8_t> data;
};

const uint8_t kRawMagic[4] = {0xFF, 'R', 'G', '2'}; // ENet would read peer id 0xF52 from it, beyond any it gives

struct RawAddress // IPv4, the host in network order (as ENet's)
{
    uint32_t host = 0;
    uint16_t port = 0;
};
// Our address the system sends to <to> from (a UDP connect sends nothing), in network order; 0 if unknown or loopback
uint32_t LocalAddressToward(const RawAddress& to);
// A datagram on a server host's socket that starts with kRawMagic, outside ENet's protocol: the coordinator's and the
// server list's (session/listing.hpp)
using RawHandler = std::function<void(const uint8_t* data, size_t size, const RawAddress& from)>;

class Transport
{
  public:
    virtual ~Transport()
    {
    }
    // The next event, without waiting; false when there is none
    virtual bool Poll(TransportEvent& event) = 0;
    // The next event, waiting up to <ms> for one
    virtual bool Wait(TransportEvent& event, int ms)
    {
        return Poll(event);
    }
    // Queued until Flush; false if the peer is gone or the packet is too big for an unreliable send
    virtual bool Send(uint32_t peer, uint8_t channel, const void* data, size_t size, bool reliable) = 0;
    virtual void Flush() = 0;
    virtual void Disconnect(uint32_t peer) = 0;
    virtual uint32_t RoundTripMs(uint32_t peer) const = 0;
    // A server host's datagrams outside ENet (RawHandler), taken while it polls, and sent at once
    virtual void SetRawHandler(const RawHandler& handler)
    {
    }
    virtual void SendRaw(const RawAddress& to, const void* data, size_t size)
    {
    }
    // After a kDisconnect while connecting: why, when the transport knows better than "no answer" (empty)
    virtual std::string FailReason() const
    {
        return std::string();
    }
};

// The largest packet a host sends or takes (64 KB): ENet drops a bigger one it receives, and a peer's data waiting to be
// read is capped at four of them
const size_t kMaxPacket = 64 * 1024;

// Listens on <port>; nullptr and <error> on failure
Transport* CreateServerTransport(uint16_t port, uint32_t maxPeers, std::string* error);
// A link's conditions for tests (--lag, --jitter, --loss, --lossburst, --spike): a delay with jitter, a part of the
// unreliable sends lost (in bursts of lossBurst on average: Gilbert-Elliott, at the same mean rate), and every
// spikeEveryS seconds spikeMs more delay for spikeOnS seconds (ramped in and out over a second)
struct LinkShape
{
    int lagMs = 0, jitterMs = 0, lossPercent = 0, lossBurst = 0;
    int spikeMs = 0, spikeOnS = 0, spikeEveryS = 0;
    int stallMs = 0, stallEveryS = 0;
    bool Any() const
    {
        return lagMs || jitterMs || lossPercent || spikeMs || stallMs;
    }
};
// A link conditioner around <inner> (taking it over), on this end's sends; use it on both ends.
Transport* CreateConditioner(Transport* inner, const LinkShape& shape);
// Starts connecting to host:port (a kConnect event follows, or kDisconnect on failure); its peer is 0
Transport* CreateClientTransport(const char* host, uint16_t port, std::string* error);
// Joins the server of a join code its router keeps closed, through the coordinator at coordinatorHost:coordinatorPort
// (port/net/coordinator/README.md, "Hole punching"): asks it from this host's socket, which the server is told to
// send to, then connects as CreateClientTransport to the server's address it answers. kDisconnect and FailReason if
// the coordinator doesn't know the code or doesn't answer, or no path opens
Transport* CreatePunchTransport(const char* coordinatorHost, uint16_t coordinatorPort, const std::string& code, std::string* error);
} // namespace net
