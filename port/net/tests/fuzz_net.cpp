// libFuzzer target for what a game server reads from its players and a client from its server: the messages of
// core/protocol.hpp and core/snapshot.hpp, read by the real Server and Client (session/) over a transport the input
// fills. The game itself is stubbed (fuzz_net_stubs.cpp): the session's code runs, the engine's doesn't, but for
// SanitizeSnapshot (engine/sanitize.cpp), which every snapshot goes through. Not part of the CMake build:
//   port/net/scripts/fuzz_net.sh <dir>   (the clang++ command lines), then <dir>/fuzz_net <corpus>
// The first byte picks:
// - a MsgType (1..13): the rest is that message's body. Its reader's result is checked (strings capped, a decode then
//   encode reads back the same), then the server (one player joined) or the client (in game) gets it, as one of
//   its peers sends it, and runs a frame.
// - 0x80 (server) or 0x81 (client): a session's events, each a header byte (kind in its low 2 bits: 0 receive,
//   1 connect, 2 disconnect, 3 a raw datagram on the server's socket; the peer in bits 2..3; bit 4: unreliable;
//   bit 5: a frame after it), its length (2 bytes, little-endian) and that many bytes. A client's first events are
//   its connection's: the welcome is one of them.
// Every packet the session sends is checked too: an unreliable one fits a packet, and the client's reads.
// FUZZ_SEEDS=<dir> writes a seed corpus there instead (messages the encoders make; with FUZZ_RECORDING=<file>, a
// client's or a server's GTA2_NET_RECORD recording, the messages it took).
#include "core/protocol.hpp"
#include "core/snapshot.hpp"
#include "engine/engine.hpp"
#include "session/client.hpp"
#include "session/server.hpp"
#include <deque>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace net;

extern int gFuzzPlayers;
void FuzzCheckSchema(); // fuzz_net_stubs.cpp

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

bool PrintableText(const std::string& s)
{
    for (char c : s)
    {
        if (c < 0x20 || c > 0x7E)
        {
            return false;
        }
    }
    return true;
}

// What a session's transport takes and gives: the input's events, and every send checked
class FuzzLink;
FuzzLink* gLink; // the transport the session made last, NULL once it deleted it

class FuzzLink : public Transport
{
  public:
    ~FuzzLink() override
    {
        gLink = gLink == this ? NULL : gLink;
    }
    bool Poll(TransportEvent& e) override
    {
        if (in.empty())
        {
            return false;
        }
        e = in.front();
        in.pop_front();
        return true;
    }
    bool Send(uint32_t peer, uint8_t channel, const void* data, size_t size, bool reliable) override
    {
        Check(size > 0 && data, "an empty send");
        Check(reliable || size <= MaxPayload(), "an unreliable send bigger than a packet");
        Check(size <= kMaxPacket, "a send bigger than kMaxPacket");
        sent.push_back(std::vector<uint8_t>((const uint8_t*)data, (const uint8_t*)data + size));
        return true;
    }
    void Flush() override
    {
    }
    void Disconnect(uint32_t peer) override
    {
    }
    uint32_t RoundTripMs(uint32_t peer) const override
    {
        return 40;
    }
    void SetRawHandler(const RawHandler& handler) override
    {
        raw = handler;
    }

    std::deque<TransportEvent> in;
    std::vector<std::vector<uint8_t>> sent;
    RawHandler raw;
};

TransportEvent Event(TransportEvent::Type type, uint32_t peer, uint8_t channel, const uint8_t* data, size_t size)
{
    TransportEvent e;
    e.type = type;
    e.peer = peer;
    e.channel = channel;
    e.data.assign(data, data + size);
    return e;
}

TransportEvent Event(TransportEvent::Type type, uint32_t peer, uint8_t channel, const BitWriter& w)
{
    return Event(type, peer, channel, w.Data().data(), w.ByteCount());
}

bool SameFields(const Schema& schema, const EntityState& a, const EntityState& b)
{
    if (a.id != b.id || a.type != b.type)
    {
        return false;
    }
    for (size_t i = 0; i < schema.types[a.type].fields.size(); i++)
    {
        if (a.f[i] != b.f[i])
        {
            return false;
        }
    }
    return true;
}

// A snapshot as ReadDelta promises it: ids strictly increasing, known types, each field within its width
void CheckSnapshot(const Schema& schema, const Snapshot& s)
{
    for (size_t k = 0; k < s.entities.size(); k++)
    {
        const EntityState& e = s.entities[k];
        Check(k == 0 || s.entities[k - 1].id < e.id, "snapshot ids not increasing");
        Check(e.type < schema.types.size(), "snapshot entity of an unknown type");
        const EntityType& t = schema.types[e.type];
        for (size_t i = 0; i < t.fields.size(); i++)
        {
            const FieldDesc& d = t.fields[i];
            if (d.bits >= 32)
            {
                continue;
            }
            const int32_t lo = d.isSigned ? -(1 << (d.bits - 1)) : 0;
            const int64_t hi = d.isSigned ? (1 << (d.bits - 1)) - 1 : (int64_t)(1u << d.bits) - 1;
            Check(e.f[i] >= lo && e.f[i] <= hi, "snapshot field beyond its width");
        }
    }
}

// <to> written as a delta from <from> reads back the same
void DeltaRoundTrip(const Schema& schema, const Snapshot& from, const Snapshot& to)
{
    BitWriter w;
    WriteDelta(w, schema, from, to);
    BitReader r(w.Data().data(), w.ByteCount());
    Snapshot back;
    Check(ReadDelta(r, schema, from, back), "a written delta doesn't read");
    Check(back.entities.size() == to.entities.size(), "delta round trip: entity count");
    for (size_t k = 0; k < to.entities.size(); k++)
    {
        Check(SameFields(schema, back.entities[k], to.entities[k]), "delta round trip: an entity differs");
    }
}

// The reader of each message on its own: what it accepts is sane, and written again reads back the same
void Decode(uint8_t type, const uint8_t* data, size_t size)
{
    BitReader r(data, size);
    switch (type)
    {
    case kMsgHello:
    {
        Hello m;
        if (ReadHello(r, m))
        {
            Check(m.build.size() <= 255 && m.name.size() <= 255, "hello strings");
            BitWriter w;
            WriteHello(w, m);
            BitReader back(w.Data().data(), w.ByteCount());
            Hello n;
            back.Bits(8);
            Check(ReadHello(back, n) && n.version == m.version && n.build == m.build && n.name == m.name && n.carInfo == m.carInfo && n.session == m.session &&
                      n.token == m.token && n.bot == m.bot,
                  "hello round trip");
            const std::string name = PlayerName(m.name, {m.build});
            Check(!name.empty() && name.size() <= kMaxName && PrintableText(name), "PlayerName");
        }
        break;
    }
    case kMsgWelcome:
    {
        Welcome m;
        if (ReadWelcome(r, m))
        {
            Check(m.slot < m.players && m.players <= kMaxPlayers && m.maps.size() <= 15 && m.zoom >= -5 && m.zoom <= 5, "welcome ranges");
            BitWriter w;
            WriteWelcome(w, m);
            BitReader back(w.Data().data(), w.ByteCount());
            Welcome n;
            back.Bits(8);
            Check(ReadWelcome(back, n) && n.version == m.version && n.slot == m.slot && n.players == m.players && n.gameType == m.gameType &&
                      n.fragLimit == m.fragLimit && n.timeLimitMin == m.timeLimitMin && n.tickMs == m.tickMs && n.police == m.police && n.kit == m.kit &&
                      n.zoom == m.zoom && n.session == m.session && n.name == m.name && n.map == m.map && n.gmp == m.gmp && n.sty == m.sty &&
                      n.scr == m.scr && n.print.gmp == m.print.gmp && n.print.sty == m.print.sty && n.print.scr == m.print.scr &&
                      n.serverTick == m.serverTick && n.maps == m.maps && n.token == m.token && n.game == m.game,
                  "welcome round trip");
            if (BadMapName(m).empty())
            {
                Check(m.map.size() <= kMaxFileName && m.gmp.find('/') == std::string::npos && m.gmp.find('.') == m.gmp.size() - 4, "bare names");
            }
        }
        break;
    }
    case kMsgReject:
    {
        Reject m;
        if (ReadReject(r, m))
        {
            Check(m.reason.size() <= 255 && PrintableText(Printable(m.reason)), "reject");
        }
        break;
    }
    case kMsgCommand:
    case kMsgNotice:
    case kMsgLeave:
    {
        std::string text;
        if (ReadText(r, text))
        {
            Check(text.size() <= 120, "text length");
            BitWriter w;
            WriteText(w, (MsgType)type, text);
            BitReader back(w.Data().data(), w.ByteCount());
            std::string again;
            back.Bits(8);
            Check(ReadText(back, again) && again == text, "text round trip");
        }
        break;
    }
    case kMsgCommands:
    {
        uint32_t ack = 0;
        InputCmd cmds[kMaxCmdsPerPacket];
        const int n = ReadCommands(r, &ack, cmds, kMaxCmdsPerPacket);
        Check(n >= -1 && n <= kMaxCmdsPerPacket, "command count");
        if (n >= 0)
        {
            for (int i = 0; i < n; i++)
            {
                Check(cmds[i].buttons < (1u << 22) && (i == 0 || cmds[i].tick == cmds[i - 1].tick + 1), "commands");
            }
            BitWriter w;
            WriteCommands(w, ack, cmds, n);
            BitReader back(w.Data().data(), w.ByteCount());
            back.Bits(8);
            uint32_t ack2 = 0;
            InputCmd again[kMaxCmdsPerPacket];
            Check(ReadCommands(back, &ack2, again, kMaxCmdsPerPacket) == n && ack2 == ack, "commands round trip");
            for (int i = 0; i < n; i++)
            {
                Check(again[i].tick == cmds[i].tick && again[i].buttons == cmds[i].buttons && again[i].typed == cmds[i].typed, "commands round trip");
            }
        }
        break;
    }
    case kMsgPings:
    {
        Pings m;
        if (ReadPings(r, m))
        {
            BitWriter w;
            WritePings(w, m);
            BitReader back(w.Data().data(), w.ByteCount());
            back.Bits(8);
            Pings n;
            Check(ReadPings(back, n) && !memcmp(n.ms, m.ms, sizeof(m.ms)), "pings round trip");
        }
        break;
    }
    case kMsgMapChange:
    {
        MapChange m;
        if (ReadMapChange(r, m))
        {
            BitWriter w;
            WriteMapChange(w, m);
            BitReader back(w.Data().data(), w.ByteCount());
            back.Bits(8);
            MapChange n;
            Check(ReadMapChange(back, n) && n.map == m.map && n.gmp == m.gmp && n.sty == m.sty && n.scr == m.scr && n.game == m.game &&
                      n.players == m.players && n.slot == m.slot && n.endTick == m.endTick,
                  "map change round trip");
        }
        break;
    }
    case kMsgSnapshot:
    {
        SnapshotHeader h;
        if (!ReadSnapshotHeader(r, h))
        {
            break;
        }
        Check(h.baseTick <= h.tick, "snapshot baseline after it");
        BitWriter w;
        WriteSnapshotHeader(w, h);
        BitReader back(w.Data().data(), w.ByteCount());
        back.Bits(8);
        SnapshotHeader n;
        Check(ReadSnapshotHeader(back, n) && n.tick == h.tick && n.baseTick == h.baseTick && n.lastCmdTick == h.lastCmdTick &&
                  !memcmp(n.forwarded.count, h.forwarded.count, sizeof(h.forwarded.count)),
              "snapshot header round trip");
        // The delta, from nothing, then the rest as a delta from that
        const Schema& schema = engine::NetSchema();
        Snapshot a, b;
        DeltaCheck check;
        if (!ReadDelta(r, schema, Snapshot(), a, &check))
        {
            break;
        }
        CheckSnapshot(schema, a);
        DeltaRoundTrip(schema, Snapshot(), a);
        if (ReadDelta(r, schema, a, b))
        {
            CheckSnapshot(schema, b);
            DeltaRoundTrip(schema, a, b);
            engine::SanitizeSnapshot(b);
            CheckSnapshot(schema, b);
        }
        engine::SanitizeSnapshot(a);
        CheckSnapshot(schema, a);
        break;
    }
    case kMsgSnapshotPart:
    {
        uint32_t tick = 0;
        int index = 0, count = 0;
        std::vector<uint8_t> piece;
        if (ReadSnapshotPart(r, &tick, &index, &count, piece))
        {
            Check(index >= 0 && index < count && count <= kMaxParts && !piece.empty() && piece.size() <= size, "snapshot part");
        }
        break;
    }
    }
}

// The client's readers on what a server sent: each message reads (a snapshot's header at least)
void CheckServerSends(const std::vector<std::vector<uint8_t>>& sent)
{
    for (const std::vector<uint8_t>& p : sent)
    {
        BitReader r(p.data(), p.size());
        const uint32_t type = r.Bits(8);
        bool ok = true;
        Welcome welcome;
        Reject reject;
        std::string text;
        Pings pings;
        MapChange change;
        SnapshotHeader h;
        uint32_t tick;
        int index, count;
        std::vector<uint8_t> piece;
        switch (type)
        {
        case kMsgWelcome: ok = ReadWelcome(r, welcome) && BadMapName(welcome).empty(); break;
        case kMsgReject: ok = ReadReject(r, reject); break;
        case kMsgNotice: ok = ReadText(r, text); break;
        case kMsgPings: ok = ReadPings(r, pings); break;
        case kMsgMapChange: ok = ReadMapChange(r, change); break;
        case kMsgSnapshot: ok = ReadSnapshotHeader(r, h); break;
        case kMsgSnapshotPart: ok = ReadSnapshotPart(r, &tick, &index, &count, piece); break;
        case kMsgPong: break;
        default: ok = false;
        }
        Check(ok, "the server sent what a client can't read");
    }
}

ServerConfig FuzzServerConfig()
{
    ServerConfig c;
    c.build = "fuzz";
    c.portTries = 1;
    c.coordinator = "127.0.0.1:27952"; // a raw datagram from peer 3 is the coordinator's
    c.slots = gFuzzPlayers;
    c.game.players = gFuzzPlayers;
    c.game.gmp = "mp1.gmp";
    c.game.sty = "mp1.sty";
    c.game.scr = "mp1.scr";
    MapFiles m{"mp1", "mp1.gmp", "mp1.sty", "mp1.scr", 4};
    c.maps = {m};
    c.voteMaps = {m, MapFiles{"mp2", "mp2.gmp", "mp2.sty", "mp2.scr", 4}};
    return c;
}

Hello FuzzHello(const char* name)
{
    Hello h;
    h.build = "fuzz";
    h.name = name;
    return h;
}

Welcome FuzzWelcome()
{
    Welcome w;
    w.slot = 1;
    w.players = (uint8_t)gFuzzPlayers;
    w.session = 7;
    w.name = "B";
    w.map = "mp1";
    w.gmp = "mp1.gmp";
    w.sty = "mp1.sty";
    w.scr = "mp1.scr";
    w.maps = {"mp1", "mp2"};
    w.token = 9;
    return w;
}

// A server started, its game going, player A joined from peer 1 (peer 2: connected, no hello yet)
Server* NewServer()
{
    std::string error;
    Server* s = new Server();
    Check(s->Start(FuzzServerConfig(), &error), "server start");
    BitWriter w;
    WriteHello(w, FuzzHello("A"));
    gLink->in.push_back(Event(TransportEvent::kConnect, 1, 0, NULL, 0));
    gLink->in.push_back(Event(TransportEvent::kReceive, 1, kChannelReliable, w));
    gLink->in.push_back(Event(TransportEvent::kConnect, 2, 0, NULL, 0));
    s->Frame();
    s->Frame();
    CheckServerSends(gLink->sent);
    gLink->sent.clear();
    return s;
}

// A client welcomed as player 1 (<welcome>), its game going: false if the welcome was refused
bool NewClient(Client& c, const std::vector<TransportEvent>& joining)
{
    ClientConfig config;
    config.build = "fuzz";
    config.name = "B";
    std::string error;
    Check(c.BeginConnect(config, &error), "client connect");
    engine::NetworkGame game;
    for (const TransportEvent& e : joining)
    {
        gLink->in.push_back(e);
    }
    for (;;)
    {
        const size_t left = gLink ? gLink->in.size() : 0;
        const int result = c.PollConnect(&game, &error);
        if (result)
        {
            return result > 0;
        }
        if (!left)
        {
            return false;
        }
    }
}

bool ClientToServer(uint8_t type)
{
    return type == kMsgHello || type == kMsgCommands || type == kMsgPing || type == kMsgCommand || type == kMsgLeave;
}

bool Unreliable(uint8_t type)
{
    return type == kMsgCommands || type == kMsgPing || type == kMsgSnapshot || type == kMsgSnapshotPart || type == kMsgPong || type == kMsgPings;
}

void OneMessage(uint8_t type, const uint8_t* data, size_t size)
{
    // A heap copy of exactly the message's bytes, so ASan sees any read past them
    std::vector<uint8_t> body(data, data + size);
    Decode(type, body.data(), body.size());
    std::vector<uint8_t> message(1, type);
    message.insert(message.end(), data, data + size);
    const uint8_t channel = Unreliable(type) ? kChannelUnreliable : kChannelReliable;
    if (ClientToServer(type))
    {
        std::unique_ptr<Server> s(NewServer());
        gLink->in.push_back(Event(TransportEvent::kReceive, 1, channel, message.data(), message.size()));
        gLink->in.push_back(Event(TransportEvent::kReceive, 2, channel, message.data(), message.size()));
        s->Frame();
        CheckServerSends(gLink->sent);
        return;
    }
    BitWriter w;
    WriteWelcome(w, FuzzWelcome());
    Client c;
    const bool in = NewClient(c, {Event(TransportEvent::kConnect, 0, 0, NULL, 0), Event(TransportEvent::kReceive, 0, kChannelReliable, w)});
    Check(in && gLink, "the client refused a good welcome");
    gLink->in.push_back(Event(TransportEvent::kReceive, 0, channel, message.data(), message.size()));
    c.Frame();
    c.AfterTick();
}

void Session(bool client, const uint8_t* data, size_t size)
{
    std::vector<TransportEvent> events;
    std::vector<bool> frameAfter;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> raws; // a raw datagram's index in <events>
    while (size >= 3)
    {
        const uint8_t head = data[0];
        size_t n = data[1] | data[2] << 8;
        data += 3, size -= 3;
        n = n < size ? n : size;
        const int kind = head & 3;
        const uint32_t peer = (head >> 2) & 3;
        const uint8_t channel = head & 0x10 ? kChannelUnreliable : kChannelReliable;
        events.push_back(Event(kind == 0 || kind == 3 ? TransportEvent::kReceive : kind == 1 ? TransportEvent::kConnect : TransportEvent::kDisconnect,
                               peer, kind == 3 ? 0xFF : channel, data, kind == 0 || kind == 3 ? n : 0));
        frameAfter.push_back((head & 0x20) != 0);
        data += n, size -= n;
    }
    size_t at = 0;
    std::unique_ptr<Server> server;
    std::unique_ptr<Client> c;
    if (client)
    {
        // The connection's events, up to the welcome: the first reliable receive after a connect
        std::vector<TransportEvent> joining;
        bool connected = false;
        for (; at < events.size(); at++)
        {
            joining.push_back(events[at]);
            if (events[at].type == TransportEvent::kConnect)
            {
                connected = true;
            }
            if (connected && events[at].type == TransportEvent::kReceive && events[at].channel == kChannelReliable)
            {
                at++;
                break;
            }
        }
        c.reset(new Client());
        if (!NewClient(*c, joining))
        {
            return;
        }
    }
    else
    {
        server.reset(NewServer());
    }
    for (; at < events.size() && gLink; at++) // no transport: the session is over (left to the menu)
    {
        const TransportEvent& e = events[at];
        if (e.channel == 0xFF && server && gLink->raw)
        {
            const std::vector<uint8_t> datagram = e.data;
            const RawAddress from = e.peer == 3 ? RawAddress{0x0100007F, 27952} : RawAddress{0x0100007F + (e.peer << 24), (uint16_t)(40000 + e.peer)};
            gLink->raw(datagram.data(), datagram.size(), from);
        }
        else if (e.channel != 0xFF)
        {
            gLink->in.push_back(e);
        }
        if (frameAfter[at] || at + 1 == events.size())
        {
            if (server)
            {
                server->Frame();
                CheckServerSends(gLink->sent);
                gLink->sent.clear();
            }
            else
            {
                c->Frame();
                c->AfterTick();
            }
        }
    }
}

// --- Seeds (FUZZ_SEEDS) ---

struct SeedDir
{
    std::string dir, prefix = "seed";
    int count = 0;
    void Put(const std::vector<uint8_t>& bytes)
    {
        char name[64];
        snprintf(name, sizeof(name), "/%s%05d", prefix.c_str(), count++);
        FILE* f = fopen((dir + name).c_str(), "wb");
        Check(f && fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size(), "writing a seed");
        fclose(f);
    }
    void Put(const BitWriter& w) // a message: its type, then its body, as the input's first byte picks it
    {
        Put(std::vector<uint8_t>(w.Data().begin(), w.Data().begin() + w.ByteCount()));
    }
};

// A session's input (0x80 server, 0x81 client), event by event
struct SessionSeed
{
    std::vector<uint8_t> bytes;
    explicit SessionSeed(bool client) : bytes(1, client ? 0x81 : 0x80)
    {
    }
    void Add(int kind, uint32_t peer, bool unreliable, bool frame, const uint8_t* data, size_t size)
    {
        size = size < 0xFFFF ? size : 0xFFFF;
        bytes.push_back((uint8_t)(kind | (peer & 3) << 2 | (unreliable ? 0x10 : 0) | (frame ? 0x20 : 0)));
        bytes.push_back((uint8_t)size);
        bytes.push_back((uint8_t)(size >> 8));
        bytes.insert(bytes.end(), data, data + size);
    }
    void Add(int kind, uint32_t peer, bool frame, const BitWriter& w)
    {
        const uint8_t type = w.ByteCount() ? w.Data()[0] : 0;
        Add(kind, peer, Unreliable(type), frame, w.Data().data(), w.ByteCount());
    }
};

uint32_t gRng = 12345;
uint32_t Next()
{
    gRng ^= gRng << 13;
    gRng ^= gRng >> 17;
    gRng ^= gRng << 5;
    return gRng;
}

// A world with an entity of every type, fields at random within their widths (a few left 0)
Snapshot SeedWorld(uint32_t tick, int entities)
{
    const Schema& schema = engine::NetSchema();
    Snapshot s;
    s.tick = tick;
    for (int k = 0; k < entities; k++)
    {
        EntityState e;
        memset(&e, 0, sizeof(e));
        e.id = k == 0 ? 0 : (uint32_t)(k * 3 + (Next() % 3));
        e.type = (uint8_t)(k == 0 ? engine::kEntityWorld : k <= 4 ? engine::kEntityPlayer : 1 + k % (schema.types.size() - 1));
        e.type = e.type == engine::kEntityWorld && k ? (uint8_t)engine::kEntityCar : e.type;
        const EntityType& t = schema.types[e.type];
        for (size_t i = 0; i < t.fields.size(); i++)
        {
            const FieldDesc& d = t.fields[i];
            const uint32_t v = Next() % 4 == 0 ? 0 : Next() & (d.bits >= 32 ? 0xFFFFFFFFu : (1u << d.bits) - 1);
            e.f[i] = (int32_t)v;
            if (d.isSigned && d.bits < 32 && (v >> (d.bits - 1)) & 1)
            {
                e.f[i] = (int32_t)(v | ~0u << d.bits);
            }
        }
        s.entities.push_back(e);
    }
    SortById(s);
    return s;
}

// <b> changed a little from <a>: some fields, one entity gone, one new
Snapshot SeedNext(const Snapshot& a, uint32_t tick)
{
    Snapshot b = a;
    b.tick = tick;
    for (EntityState& e : b.entities)
    {
        const EntityType& t = engine::NetSchema().types[e.type];
        for (int n = 0; n < 3; n++)
        {
            const size_t i = Next() % t.fields.size();
            const FieldDesc& d = t.fields[i];
            e.f[i] = d.bits >= 32 ? e.f[i] + 1 : (int32_t)((e.f[i] + 1) & ((1 << (d.bits - 1)) - 1));
        }
    }
    if (b.entities.size() > 2)
    {
        b.entities.erase(b.entities.begin() + 2);
    }
    EntityState e = b.entities.back();
    e.id += 7;
    b.entities.push_back(e);
    return b;
}

BitWriter SnapshotMessage(uint32_t tick, uint32_t baseTick, const Snapshot& base, const Snapshot& snap, bool check)
{
    SnapshotHeader h;
    h.tick = tick;
    h.baseTick = baseTick;
    h.lastCmdTick = tick + 2;
    h.forwarded.count[0] = 2;
    h.forwarded.controls[0][0] = 0x12;
    h.forwarded.controls[0][1] = 0x12;
    h.forwarded.count[2] = 4;
    BitWriter w;
    WriteSnapshotHeader(w, h);
    WriteDelta(w, engine::NetSchema(), base, snap, check);
    return w;
}

void WriteSeeds(const char* dir)
{
    SeedDir out{dir};
    BitWriter w;
    auto put = [&](auto write) {
        w.Clear();
        write();
        out.Put(w);
    };
    // One message each
    Hello hello = FuzzHello("Ana");
    put([&] { WriteHello(w, hello); });
    hello.session = 7, hello.token = 9, hello.bot = true, hello.name = "\xc3\xa9t\xc3\xa9 caf\xc3\xa9 longer than fifteen";
    put([&] { WriteHello(w, hello); });
    put([&] { WriteWelcome(w, FuzzWelcome()); });
    put([&] { WriteReject(w, Reject{"the server is full"}); });
    InputCmd cmds[kMaxCmdsPerPacket] = {{5, 0x12, 0}, {6, 0x12, 0}, {7, 0x200000 | 0x1E000 | 0x40, 'a'}, {8, 0x40, 0}};
    put([&] { WriteCommands(w, 3, cmds, 4); });
    put([&] { WriteCommands(w, 0, cmds, 0); });
    for (const char* text : {"/ready", "/map 2", "/yes", "/no", "/kick 1", "/snapbad 5 4 17", "hello all"})
    {
        put([&] { WriteText(w, kMsgCommand, text); });
    }
    put([&] { WriteText(w, kMsgNotice, "Ana joined"); });
    put([&] { WriteText(w, kMsgLeave, "your copy of mp1 differs"); });
    put([&] {
        w.Bits(kMsgPing, 8);
        w.Bits(123456, 32);
        w.Bits(80, 16);
    });
    put([&] {
        w.Bits(kMsgPong, 8);
        w.Bits(123456, 32);
        w.Bits(80, 16);
    });
    Pings pings;
    pings.ms[0] = 30, pings.ms[1] = kPingBot, pings.ms[3] = 4095;
    put([&] { WritePings(w, pings); });
    MapChange change{"mp2", "mp2.gmp", "mp2.sty", "mp2.scr", {}, 1, (uint8_t)gFuzzPlayers, 1, 400};
    put([&] { WriteMapChange(w, change); });
    // Snapshots: a full one, then the decode mode's second delta from it
    const Snapshot a = SeedWorld(10, 24), b = SeedNext(a, 11);
    for (bool check : {false, true})
    {
        w = SnapshotMessage(10, 10, Snapshot(), a, check);
        WriteDelta(w, engine::NetSchema(), a, b);
        out.Put(w);
    }
    const Snapshot big = SeedWorld(12, 200);
    const BitWriter whole = SnapshotMessage(12, 12, Snapshot(), big, false);
    std::vector<std::vector<uint8_t>> parts;
    WriteSnapshotParts(std::vector<uint8_t>(whole.Data().begin(), whole.Data().begin() + whole.ByteCount()), 12, parts);
    for (const std::vector<uint8_t>& p : parts)
    {
        out.Put(p);
    }
    // A server's session: a second player joins, commands, chat, votes, pings, a leave and a raw datagram
    {
        SessionSeed s(false);
        w.Clear();
        WriteHello(w, FuzzHello("Bob"));
        s.Add(0, 2, true, w);
        for (uint32_t t = 3; t < 12; t++)
        {
            InputCmd c[3] = {{t, 0x12, 0}, {t + 1, 0x13, 0}, {t + 2, 0x200000 | 0x1E000, 'a'}};
            w.Clear();
            WriteCommands(w, t - 1, c, 3);
            s.Add(0, t % 2 + 1, t % 3 == 0, w);
        }
        for (const char* text : {"/ready", "/map 2", "/yes", "/kick 2", "/no"})
        {
            w.Clear();
            WriteText(w, kMsgCommand, text);
            s.Add(0, 1, true, w);
        }
        w.Clear();
        w.Bits(kMsgPing, 8);
        w.Bits(1000, 32);
        w.Bits(50, 16);
        s.Add(0, 2, false, w);
        w.Clear();
        WriteText(w, kMsgLeave, "bye");
        s.Add(0, 2, false, w);
        s.Add(2, 2, false, true, NULL, 0);
        s.Add(1, 3, false, false, NULL, 0);
        w.Clear();
        WriteHello(w, FuzzHello("Bob"));
        s.Add(0, 3, true, w);
        const uint8_t info[] = {0xFF, 'R', 'G', '2', 5, 1, 2, 3, 4};
        s.Add(3, 0, false, true, info, sizeof(info));
        out.Put(s.bytes);
    }
    // The coordinator's datagrams to a listed server (testdata/coordinator_wire.txt), from peer 3, its address
    {
        SessionSeed s(false);
        FILE* f = fopen(NET_TESTDATA "/coordinator_wire.txt", "r");
        char line[1200], name[32], hex[1024];
        while (f && fgets(line, sizeof(line), f))
        {
            if (sscanf(line, "%31s %1023s", name, hex) != 2)
            {
                continue;
            }
            std::vector<uint8_t> bytes;
            for (size_t i = 0; hex[i] && hex[i + 1]; i += 2)
            {
                unsigned v;
                sscanf(hex + i, "%2x", &v);
                bytes.push_back((uint8_t)v);
            }
            if (name[0] != '#' && bytes.size() > 4 && bytes[0] == 0xFF)
            {
                s.Add(3, 3, false, true, bytes.data(), bytes.size());
            }
        }
        if (f)
        {
            fclose(f);
        }
        out.Put(s.bytes);
    }
    // A client's session: welcomed, snapshots (full, deltas, in parts), pings, a notice, a map change, a reject
    {
        SessionSeed s(true);
        s.Add(1, 0, false, false, NULL, 0);
        w.Clear();
        WriteWelcome(w, FuzzWelcome());
        s.Add(0, 0, false, w);
        Snapshot prev = SeedWorld(1, 12);
        s.Add(0, 0, true, SnapshotMessage(1, 1, Snapshot(), prev, false));
        for (uint32_t t = 2; t < 10; t++)
        {
            const Snapshot next = SeedNext(prev, t);
            s.Add(0, 0, true, SnapshotMessage(t, t - 1, prev, next, t == 5));
            prev = next;
        }
        for (const std::vector<uint8_t>& p : parts)
        {
            s.Add(0, 0, true, false, p.data(), p.size());
        }
        w.Clear();
        WritePings(w, pings);
        s.Add(0, 0, false, w);
        w.Clear();
        WriteText(w, kMsgNotice, "a vote: map 2");
        s.Add(0, 0, true, w);
        w.Clear();
        WriteMapChange(w, change);
        s.Add(0, 0, true, w);
        w.Clear();
        WriteReject(w, Reject{"kicked by vote"});
        s.Add(0, 0, true, w);
        out.Put(s.bytes);
    }
    printf("fuzz: %d seeds in %s\n", out.count, dir);
}

// A client's or a server's recording (GTA2_NET_RECORD): each message it took, and its session in pieces
void RecordingSeeds(const char* path, const char* dir)
{
    const char* base = strrchr(path, '/');
    SeedDir out{dir, base ? base + 1 : path};
    std::string error;
    std::vector<TransportEvent> events;
    ClientReplay client;
    Welcome welcome;
    ServerStart start;
    ServerReplay server;
    const bool isServer = ServerReplay::IsServerRecording(path);
    Check(isServer ? server.Open(path, &start, &error) : client.Open(path, &welcome, &error), error.c_str());
    // A client's session starts with its welcome, as this harness's client takes it (no map print: the stub's CRCs)
    welcome.print = MapPrint();
    welcome.slot = welcome.slot < (uint8_t)gFuzzPlayers ? welcome.slot : 1;
    welcome.players = (uint8_t)gFuzzPlayers;
    BitWriter w;
    WriteWelcome(w, welcome);
    std::unique_ptr<SessionSeed> session;
    int frames = 0, messages = 0;
    std::set<std::vector<uint8_t>> seen;
    for (;;)
    {
        uint32_t a, b, c;
        events.clear();
        if (!(isServer ? server.Frame(&a, &b, events) : client.Frame(&a, &b, &c, events)))
        {
            break;
        }
        if (!session)
        {
            session.reset(new SessionSeed(!isServer));
            if (!isServer)
            {
                session->Add(1, 0, false, false, NULL, 0);
                session->Add(0, 0, false, w);
            }
        }
        for (size_t k = 0; k < events.size(); k++)
        {
            const TransportEvent& e = events[k];
            const int kind = e.type == TransportEvent::kReceive ? 0 : e.type == TransportEvent::kConnect ? 1 : 2;
            if (e.type == TransportEvent::kNone)
            {
                continue;
            }
            // The server's peers as 1 to 3 (the harness's first player is 1)
            session->Add(kind, isServer ? 1 + e.peer % 3 : 0, e.channel == kChannelUnreliable, k + 1 == events.size(), e.data.data(), e.data.size());
            if (kind == 0 && !e.data.empty() && messages < 3000 && seen.insert(e.data).second)
            {
                out.Put(e.data);
                messages++;
            }
        }
        if (++frames % 40 == 0 || session->bytes.size() > 60000)
        {
            out.Put(session->bytes);
            session.reset();
        }
    }
    if (session)
    {
        out.Put(session->bytes);
    }
    printf("fuzz: %d frames, %d seeds from %s in %s\n", frames, out.count, path, dir);
}
} // namespace

// std::random_device (the server's secret, the listing's nonce): fixed, so that a run is the same every time and a
// coordinator's ack can match the nonce (bytes 1 2 3 4, as in testdata/coordinator_wire.txt)
extern "C" unsigned int __wrap__ZNSt13random_device9_M_getvalEv(void*)
{
    return 0x04030201;
}

Transport* FuzzTransport()
{
    gLink = new FuzzLink();
    return gLink;
}

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv)
{
    FuzzCheckSchema();
    if (const char* dir = getenv("FUZZ_SEEDS"))
    {
        if (const char* recording = getenv("FUZZ_RECORDING"))
        {
            RecordingSeeds(recording, dir);
        }
        else
        {
            WriteSeeds(dir);
        }
        fflush(stdout);
        _Exit(0);
    }
    if (!getenv("FUZZ_VERBOSE"))
    {
        Check(freopen("/dev/null", "w", stdout) != NULL, "stdout");
    }
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1)
    {
        return 0;
    }
    const uint8_t pick = data[0];
    data++, size--;
    if (pick >= kMsgHello && pick <= kMsgPings)
    {
        OneMessage(pick, data, size);
    }
    else if (pick == 0x80 || pick == 0x81)
    {
        Session(pick == 0x81, data, size);
    }
    return 0;
}
