// port/net core tests (ctest): no game, no network; a failed CHECK prints and exits 1.
#include "check.hpp"
#include "../core/bitstream.hpp"
#include "../core/car_order.hpp"
#include "../core/crc32.hpp"
#include "../core/list_json.hpp"
#include "../core/map_files.hpp"
#include "../core/map_players.hpp"
#include "../core/protocol.hpp"
#include "../core/rate_limit.hpp"
#include "../core/snapshot.hpp"
#include "../core/spawn_spots.hpp"
#include "../../src/cd_scripts.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <set>
#include <vector>


namespace
{
unsigned gSeed = 1;
uint32_t Rand()
{
    gSeed = gSeed * 1103515245u + 12345u;
    return (gSeed >> 8) ^ (gSeed << 13);
}

void TestBits()
{
    net::BitWriter w;
    std::vector<uint32_t> values, widths;
    for (int i = 0; i < 2000; i++)
    {
        const uint32_t n = 1 + Rand() % 32;
        const uint32_t v = n == 32 ? Rand() : Rand() & ((1u << n) - 1);
        w.Bits(v, (int)n);
        values.push_back(v);
        widths.push_back(n);
    }
    w.VarU(0);
    w.VarU(127);
    w.VarU(128);
    w.VarU(0xFFFFFFFFu);
    w.VarS(-1);
    w.VarS(-2147483647 - 1);
    w.VarS(12345);
    w.Bool(true);
    const char text[] = "gta2";
    w.Bytes(text, 4);
    net::BitReader r(w.Data().data(), w.ByteCount());
    for (size_t i = 0; i < values.size(); i++)
    {
        CHECK(r.Bits((int)widths[i]) == values[i]);
    }
    CHECK(r.VarU() == 0);
    CHECK(r.VarU() == 127);
    CHECK(r.VarU() == 128);
    CHECK(r.VarU() == 0xFFFFFFFFu);
    CHECK(r.VarS() == -1);
    CHECK(r.VarS() == -2147483647 - 1);
    CHECK(r.VarS() == 12345);
    CHECK(r.Bool());
    char back[4];
    CHECK(r.Bytes(back, 4) && !memcmp(back, text, 4));
    CHECK(!r.Overflow());
    r.Bits(16);
    CHECK(r.Overflow()); // past the end: zeros, and remembered
    CHECK(r.Bits(8) == 0);

    const uint8_t endless[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    net::BitReader bad(endless, sizeof(endless));
    bad.VarU();
    CHECK(bad.Overflow()); // a VarU longer than 5 steps is rejected
}

net::Schema TestSchema()
{
    net::Schema s;
    net::EntityType car = {"car", {{"x", 22, false}, {"y", 22, false}, {"z", 17, false}, {"rot", 11, false}, {"vx", 16, true}, {"model", 7, false}}};
    net::EntityType ped = {"ped", {{"x", 22, false}, {"y", 22, false}, {"health", 8, false}, {"raw", 32, true}}};
    net::EntityType wide = {"wide", {}}; // more fields than a 32-bit mask
    for (int i = 0; i < 110; i++) // more than a 32-bit or 64-bit mask holds
    {
        wide.fields.push_back(net::FieldDesc{"w", (uint8_t)(i % 2 ? 9 : 32), i % 3 == 0});
    }
    s.types.push_back(car);
    s.types.push_back(ped);
    s.types.push_back(wide);
    return s;
}

net::EntityState Entity(uint32_t id, uint8_t type, const net::Schema& s)
{
    net::EntityState e;
    memset(&e, 0, sizeof(e));
    e.id = id;
    e.type = type;
    for (size_t i = 0; i < s.types[type].fields.size(); i++)
    {
        const net::FieldDesc& d = s.types[type].fields[i];
        uint32_t v = Rand();
        if (d.bits < 32)
        {
            v &= (1u << d.bits) - 1;
            if (d.isSigned && (v >> (d.bits - 1)) & 1)
            {
                v |= ~0u << d.bits;
            }
        }
        e.f[i] = (int32_t)v;
    }
    return e;
}

bool Same(const net::Snapshot& a, const net::Snapshot& b)
{
    if (a.entities.size() != b.entities.size())
    {
        return false;
    }
    for (size_t i = 0; i < a.entities.size(); i++)
    {
        if (a.entities[i].id != b.entities[i].id || a.entities[i].type != b.entities[i].type ||
            memcmp(a.entities[i].f, b.entities[i].f, sizeof(a.entities[i].f)))
        {
            return false;
        }
    }
    return true;
}

void RoundTrip(const net::Schema& s, const net::Snapshot& from, const net::Snapshot& to, size_t* pBytes = NULL)
{
    net::BitWriter w;
    net::WriteDelta(w, s, from, to);
    net::BitReader r(w.Data().data(), w.ByteCount());
    net::Snapshot got;
    CHECK(net::ReadDelta(r, s, from, got));
    CHECK(Same(got, to));
    if (pBytes)
    {
        *pBytes = w.ByteCount();
    }
}

void TestDelta()
{
    const net::Schema s = TestSchema();
    net::Snapshot empty, a, b;
    for (uint32_t id = 1; id < 200; id += 1 + Rand() % 3)
    {
        a.entities.push_back(Entity(id, (uint8_t)(Rand() % 3), s));
    }
    RoundTrip(s, empty, a); // everything new
    RoundTrip(s, a, a); // nothing changed
    size_t bytes = 0;
    RoundTrip(s, a, a, &bytes);
    CHECK(bytes <= 2); // an unchanged world costs the entry count only

    // Change a few fields, remove some, add some, and give one id to another type
    b = a;
    b.entities.erase(b.entities.begin() + 3);
    b.entities.erase(b.entities.begin() + 10);
    b.entities[0].f[0] += 5;
    b.entities[5].f[2] ^= 1;
    for (size_t k = 0; k < b.entities.size(); k++)
    {
        if (b.entities[k].type == 2)
        {
            b.entities[k].f[45] ^= 1; // fields in the mask's second and fourth word
            b.entities[k].f[100] ^= 1;
            break;
        }
    }
    b.entities[7] = Entity(b.entities[7].id, (uint8_t)((b.entities[7].type + 1) % 3), s);
    b.entities.push_back(Entity(500, 0, s));
    b.entities.push_back(Entity(501, 1, s));
    b.entities.push_back(Entity(502, 2, s));
    net::SortById(b);
    RoundTrip(s, a, b);
    RoundTrip(s, b, a);
    RoundTrip(s, b, empty); // everything removed

    // Random worlds against each other
    for (int round = 0; round < 200; round++)
    {
        net::Snapshot x, y;
        for (uint32_t id = 0; id < 300; id++)
        {
            if (Rand() % 3 == 0)
            {
                x.entities.push_back(Entity(id, (uint8_t)(Rand() % 3), s));
            }
            if (Rand() % 3 == 0)
            {
                y.entities.push_back(Entity(id, (uint8_t)(Rand() % 3), s));
            }
        }
        RoundTrip(s, x, y);
    }

    // The check's hashes (GTA2_NET_SNAPCHECK): read against the sender's baseline, nothing is wrong; against another
    // one, the entities carried from it are named. Without them, nothing is checked
    {
        net::BitWriter cw;
        net::WriteDelta(cw, s, a, b, true);
        net::BitReader cr(cw.Data().data(), cw.ByteCount());
        net::Snapshot got;
        net::DeltaCheck check;
        CHECK(net::ReadDelta(cr, s, a, got, &check) && Same(got, b) && check.checked && check.bad.empty());
        net::Snapshot other = a;
        other.entities[1].f[0] += 1; // carried unchanged into b
        net::BitReader cr2(cw.Data().data(), cw.ByteCount());
        CHECK(net::ReadDelta(cr2, s, other, got, &check) && check.bad.size() == 1 && got.entities[check.bad[0]].id == a.entities[1].id &&
              check.how[check.bad[0]] == net::DeltaCheck::kCarried);
        net::BitWriter pw;
        net::WriteDelta(pw, s, a, b);
        net::BitReader pr(pw.Data().data(), pw.ByteCount());
        net::DeltaCheck none;
        CHECK(net::ReadDelta(pr, s, a, got, &none) && !none.checked);
    }

    // A truncated delta is rejected, never read past its end
    net::BitWriter w;
    net::WriteDelta(w, s, empty, a);
    for (size_t cut = 0; cut + 1 < w.ByteCount(); cut += 7)
    {
        net::BitReader r(w.Data().data(), cut);
        net::Snapshot got;
        CHECK(!net::ReadDelta(r, s, empty, got));
    }
    // Garbage is rejected or read safely
    for (int round = 0; round < 2000; round++)
    {
        uint8_t junk[64];
        for (size_t i = 0; i < sizeof(junk); i++)
        {
            junk[i] = (uint8_t)Rand();
        }
        net::BitReader r(junk, 1 + Rand() % sizeof(junk));
        net::Snapshot got;
        net::ReadDelta(r, s, a, got);
    }
    // Ids that wrap around 2^32 back to one taken: refused (the entities must stay sorted and unique)
    net::BitWriter wrap;
    wrap.VarU(3);
    for (uint32_t gap : {5u, 0xFFFFFFFFu, 1u})
    {
        wrap.VarU(gap);
        wrap.Bits(1, 2); // a new entity
        wrap.VarU(0);
        wrap.Bits(0, (int)s.types[0].fields.size()); // its fields, all 0
    }
    net::BitReader wr(wrap.Data().data(), wrap.ByteCount());
    net::Snapshot wrapped;
    CHECK(!net::ReadDelta(wr, s, empty, wrapped));

    // A baseline at the entity cap takes no more: a hostile server can't grow the client's snapshots without end
    net::Snapshot full, more;
    for (uint32_t id = 1; id <= net::kMaxEntities; id++)
    {
        full.entities.push_back(Entity(id, 0, s));
    }
    RoundTrip(s, empty, full);
    more = full;
    more.entities.push_back(Entity((uint32_t)net::kMaxEntities + 1, 0, s));
    net::BitWriter mw;
    net::WriteDelta(mw, s, full, more);
    net::BitReader mr(mw.Data().data(), mw.ByteCount());
    net::Snapshot got;
    CHECK(!net::ReadDelta(mr, s, full, got));
}

net::MapManifest TestManifest(const char* name, const char* gmp, const char* sty, const char* scr)
{
    net::MapManifest m;
    m.name = name;
    m.title = std::string(name) + " title";
    m.players = 6;
    const char* files[] = {gmp, sty, scr};
    for (int k = 0; k < net::kMapFileKinds; k++)
    {
        m.files[k].name = files[k];
        m.files[k].size = 1000u + (uint32_t)k;
        m.files[k].hash = net::HashBytes(files[k], strlen(files[k]));
    }
    return m;
}

void TestMessages()
{
    net::Welcome w;
    w.slot = 2;
    w.players = 6;
    w.gameType = 3;
    w.fragLimit = 25;
    w.tickMs = 33;
    w.session = 0xDEADBEEF;
    w.name = "PLAYER 2";
    w.map = TestManifest("downtown-6p", "wil-multi.gmp", "wil.sty", "downtown-6P.scr");
    w.serverTick = 123456;
    w.maps = {TestManifest("mp1-6p", "MP1-comp.gmp", "wil.sty", "MP1-6P.scr"), TestManifest("mp2-6p", "MP2-comp.gmp", "wil.sty", "MP2-6P.scr"), w.map};
    w.token = 0xC0FFEE11;
    w.game = 513;
    w.zoom = -5;
    net::BitWriter bw;
    net::WriteWelcome(bw, w);
    net::BitReader br(bw.Data().data(), bw.ByteCount());
    CHECK(br.Bits(8) == net::kMsgWelcome);
    net::Welcome got;
    CHECK(net::ReadWelcome(br, got));
    CHECK(got.slot == 2 && got.players == 6 && got.gameType == 3 && got.fragLimit == 25 && got.serverTick == 123456 && got.maps == w.maps &&
          got.session == w.session && got.name == w.name && got.map == w.map && got.token == w.token && got.game == 513 && got.zoom == -5);
    CHECK(net::BadMapName(got).empty());

    // The most player slots, the last one this client's; one more is refused
    for (int players : {net::kMaxPlayers, net::kMaxPlayers + 1})
    {
        w.players = (uint8_t)players;
        w.slot = (uint8_t)(net::kMaxPlayers - 1);
        net::BitWriter mw;
        net::WriteWelcome(mw, w);
        net::BitReader mr(mw.Data().data(), mw.ByteCount());
        CHECK(mr.Bits(8) == net::kMsgWelcome);
        CHECK(net::ReadWelcome(mr, got) == (players <= net::kMaxPlayers));
    }
    // A game type or a step out of range is refused: the game assumes 1-3, and a 1 ms step would run it at 1000 Hz
    w.players = 6;
    for (int k = 0; k < 4; k++)
    {
        net::Welcome bad = w;
        bad.gameType = k == 0 ? 0 : k == 1 ? 4 : 1;
        bad.tickMs = (uint16_t)(k == 2 ? net::kMinTickMs - 1 : k == 3 ? net::kMaxTickMs + 1 : 33);
        net::BitWriter bw2;
        net::WriteWelcome(bw2, bad);
        net::BitReader br2(bw2.Data().data(), bw2.ByteCount());
        CHECK(br2.Bits(8) == net::kMsgWelcome && !net::ReadWelcome(br2, got));
    }

    net::Hello hello;
    hello.build = "0.1.0-dev 1a2b3c4d5e";
    hello.name = "me";
    hello.carInfo = 0xFFFFFFFF;
    hello.session = 0x12345678;
    hello.token = 0x9ABCDEF0;
    net::BitWriter hw2;
    net::WriteHello(hw2, hello);
    net::BitReader hr2(hw2.Data().data(), hw2.ByteCount());
    net::Hello hgot;
    CHECK(hr2.Bits(8) == net::kMsgHello && net::ReadHello(hr2, hgot) && hgot.version == net::kProtocolVersion && hgot.build == hello.build &&
          hgot.name == "me" && hgot.carInfo == 0xFFFFFFFF && hgot.session == hello.session && hgot.token == hello.token && !hgot.bot);
    hello.bot = true;
    net::BitWriter hw3;
    net::WriteHello(hw3, hello);
    net::BitReader hr3(hw3.Data().data(), hw3.ByteCount());
    CHECK(hr3.Bits(8) == net::kMsgHello && net::ReadHello(hr3, hgot) && hgot.bot && hgot.token == hello.token);
    CHECK(hgot.password.empty());
    hello.password = "SECRET";
    net::BitWriter hw4;
    net::WriteHello(hw4, hello);
    net::BitReader hr4(hw4.Data().data(), hw4.ByteCount());
    CHECK(hr4.Bits(8) == net::kMsgHello && net::ReadHello(hr4, hgot) && hgot.bot && hgot.password == "SECRET");
    net::Reject reject, rgot;
    reject.reason = "wrong password";
    reject.kind = net::Reject::kWrongPassword;
    net::BitWriter rw;
    net::WriteReject(rw, reject);
    net::BitReader rr(rw.Data().data(), rw.ByteCount());
    CHECK(rr.Bits(8) == net::kMsgReject && net::ReadReject(rr, rgot) && rgot.reason == reject.reason && rgot.kind == reject.kind);

    // A command and a notice: a line of text each, cut at 120 characters
    for (net::MsgType type : {net::kMsgCommand, net::kMsgNotice})
    {
        net::BitWriter tw;
        net::WriteText(tw, type, "/map 2");
        net::BitReader tr(tw.Data().data(), tw.ByteCount());
        std::string text;
        CHECK(tr.Bits(8) == type && net::ReadText(tr, text) && text == "/map 2");
    }
    net::BitWriter lw;
    net::WriteText(lw, net::kMsgNotice, std::string(200, 'x'));
    net::BitReader lr(lw.Data().data(), lw.ByteCount());
    std::string longText;
    CHECK(lr.Bits(8) == net::kMsgNotice && net::ReadText(lr, longText) && longText.size() == 120);

    // The pings: none, a bot, a ping, one capped at kPingMax
    net::Pings pings;
    pings.ms[0] = net::kPingBot;
    pings.ms[1] = 37;
    pings.ms[net::kMaxPlayers - 1] = 9000;
    net::BitWriter pw;
    net::WritePings(pw, pings);
    net::BitReader pr(pw.Data().data(), pw.ByteCount());
    net::Pings pgot;
    CHECK(pr.Bits(8) == net::kMsgPings && net::ReadPings(pr, pgot) && pgot.ms[0] == net::kPingBot && pgot.ms[1] == 37 &&
          pgot.ms[2] == net::kPingNone && pgot.ms[net::kMaxPlayers - 1] == net::kPingMax);

    // A pong is the ping's bytes back, never more than a ping has
    std::vector<uint8_t> ping(2000, 0xAB);
    ping[0] = net::kMsgPing;
    const std::vector<uint8_t> pong = net::PongFor(ping);
    CHECK(pong.size() == net::kPingBytes && pong[0] == net::kMsgPong && pong[1] == 0xAB);
    CHECK(net::PongFor(std::vector<uint8_t>(1, net::kMsgPing)).size() == 1 && net::PongFor(std::vector<uint8_t>()).empty());

    net::MapChange mc;
    mc.map = TestManifest("mp1-6p", "MP1-comp.gmp", "wil.sty", "MP1-6P.scr");
    mc.game = 513;
    mc.players = (uint8_t)net::kMaxPlayers;
    mc.slot = (uint8_t)(net::kMaxPlayers - 1);
    mc.endTick = 123456789;
    net::BitWriter mw;
    net::WriteMapChange(mw, mc);
    net::BitReader mr(mw.Data().data(), mw.ByteCount());
    CHECK(mr.Bits(8) == net::kMsgMapChange);
    net::MapChange mgot;
    CHECK(net::ReadMapChange(mr, mgot) && mgot.game == 513 && mgot.map == mc.map && mgot.players == net::kMaxPlayers &&
          mgot.slot == net::kMaxPlayers - 1 && mgot.endTick == 123456789);

    // The last two have a key press: what it typed follows each (0xE9: an AZERTY's é)
    net::InputCmd cmds[5] = {{100, 1, 0}, {101, 1, 0}, {102, 0x10, 0}, {103, 0x3FFFFF, 0xE9}, {104, 0x3FFFFF, 'q'}};
    net::BitWriter cw;
    net::WriteCommands(cw, 98, cmds, 5);
    CHECK(cw.ByteCount() <= 20); // 8 + 8 + 4 + 8 + 3 x 23 + 2 + 2 x 16 bits
    net::BitReader cr(cw.Data().data(), cw.ByteCount());
    CHECK(cr.Bits(8) == net::kMsgCommands);
    uint32_t ack = 0;
    net::InputCmd back[net::kMaxCmdsPerPacket];
    CHECK(net::ReadCommands(cr, &ack, back, net::kMaxCmdsPerPacket) == 5);
    CHECK(ack == 98);
    for (int i = 0; i < 5; i++)
    {
        CHECK(back[i].tick == cmds[i].tick && back[i].buttons == cmds[i].buttons && back[i].typed == cmds[i].typed);
    }

    net::SnapshotHeader h = {5000, 4990, 4998}, hb;
    h.forwarded.count[1] = 3;
    h.forwarded.controls[1][0] = 0x101;
    h.forwarded.controls[1][1] = 0x101;
    h.forwarded.controls[1][2] = 0xFFF;
    h.forwarded.count[5] = 1;
    h.forwarded.controls[5][0] = 0x020;
    net::BitWriter hw;
    net::WriteSnapshotHeader(hw, h);
    net::BitReader hr(hw.Data().data(), hw.ByteCount());
    CHECK(hr.Bits(8) == net::kMsgSnapshot);
    CHECK(net::ReadSnapshotHeader(hr, hb) && hb.tick == 5000 && hb.baseTick == 4990 && hb.lastCmdTick == 4998);
    CHECK(hb.forwarded.count[0] == 0 && hb.forwarded.count[1] == 3 && hb.forwarded.count[5] == 1);
    CHECK(hb.forwarded.controls[1][0] == 0x101 && hb.forwarded.controls[1][1] == 0x101 && hb.forwarded.controls[1][2] == 0xFFF);
    CHECK(hb.forwarded.controls[5][0] == 0x020);

    // Every slot with inputs, the last one too
    net::SnapshotHeader all = {7000, 7000, 6999}, allb;
    for (int i = 0; i < net::kMaxForwardSlots; i++)
    {
        all.forwarded.count[i] = 1;
        all.forwarded.controls[i][0] = (uint16_t)(0x100 + i);
    }
    net::BitWriter aw;
    net::WriteSnapshotHeader(aw, all);
    net::BitReader ar(aw.Data().data(), aw.ByteCount());
    CHECK(ar.Bits(8) == net::kMsgSnapshot && net::ReadSnapshotHeader(ar, allb));
    for (int i = 0; i < net::kMaxForwardSlots; i++)
    {
        CHECK(allb.forwarded.count[i] == 1 && allb.forwarded.controls[i][0] == 0x100 + i);
    }
}

// zlib's CRC-32, in one go or in pieces
// Five wrong passwords lock an IP until a minute after the first, by the clock; a full table drops its oldest entry
void TestPasswordTries()
{
    net::PasswordTries tries;
    for (int i = 0; i < net::PasswordTries::kTries; i++)
    {
        CHECK(!tries.Locked(1, 1000 + i));
        tries.Wrong(1, 1000 + i);
    }
    CHECK(tries.Locked(1, 1000 + net::PasswordTries::kMinuteMs - 1) && !tries.Locked(2, 2000));
    CHECK(!tries.Locked(1, 1000 + net::PasswordTries::kMinuteMs));
    for (int i = 0; i < net::PasswordTries::kTries; i++)
    {
        tries.Wrong(7, 5000);
    }
    for (uint32_t ip = 100; ip < 100 + net::PasswordTries::kMaxIPs; ip++)
    {
        CHECK(!tries.Locked(ip, 6000));
        tries.Wrong(ip, 6000);
    }
    CHECK(!tries.Locked(7, 6000) && !tries.Locked(99999, 6000)); // 7, the oldest, made room
}

// A burst of commands, then one per interval
void TestCommandBudget()
{
    net::CommandBudget budget;
    for (int i = 0; i < net::CommandBudget::kBurst; i++)
    {
        CHECK(budget.Take(1000));
    }
    CHECK(!budget.Take(1000) && !budget.Take(1000 + net::CommandBudget::kEveryMs - 1));
    CHECK(budget.Take(1000 + net::CommandBudget::kEveryMs) && !budget.Take(1000 + net::CommandBudget::kEveryMs));
    CHECK(budget.Take(100000) && budget.Take(100000));
}

void TestCrc()
{
    CHECK(net::Crc32("123456789", 9) == 0xCBF43926u);
    CHECK(net::Crc32("56789", 5, net::Crc32("1234", 4)) == 0xCBF43926u);
    CHECK(net::Crc32("", 0) == 0);
}

// Players' names: printable, 15 characters at most, never the same as another's but for case
void TestNames()
{
    const std::vector<std::string> none;
    CHECK(net::PlayerName("bob", none) == "bob");
    CHECK(net::PlayerName("", none) == "PLAYER");
    CHECK(net::PlayerName("  \t\x01 ", none) == "PLAYER");
    CHECK(net::PlayerName("  a\x7f b  ", none) == "a b");
    CHECK(net::PlayerName("ABCDEFGHIJKLMNOPQRST", none) == "ABCDEFGHIJKLMNO");
    CHECK(net::PlayerName("PLAYER", {"player"}) == "PLAYER 2");
    CHECK(net::PlayerName("", {"PLAYER", "PLAYER 2"}) == "PLAYER 3");
    CHECK(net::PlayerName("ABCDEFGHIJKLMNO", {"abcdefghijklmno"}) == "ABCDEFGHIJKLM 2");
    CHECK(net::PlayerName("bob", {"alice"}) == "bob");
    CHECK(net::PlayerName("J\xc3\xa9r\xc3\xb4me\x1b[2J", none) == "Jerome[2J");
    CHECK(net::FoldAccents("\xc3\x86sop \xc5\x81\xc3\xb3" "d\xc5\xba stra\xc3\x9f\x65") == "AEsop Lodz strasse");
    CHECK(net::FoldAccents("a\xe2\x82\xac\xf0\x9f\x98\x80\xc3\xd7\xc3\x97" "b") == "ab");
}

// File names from the network: a bare name in data/ with its extension, nothing that could be a path
void TestFileNames()
{
    for (const char* ok : {"wil.sty", "MP1-comp.gmp", "Industrial-6P.SCR", "downtown-6P.scr", "a_b-c.sty", "abcdefghijklmnopqrst.gmp"})
    {
        const char* dot = strrchr(ok, '.');
        CHECK(net::BareFileName(ok, dot));
    }
    CHECK(net::BareFileName("downtown-6p", ""));
    const std::string hostile[] = {
        "", ".sty", "abcdefghijklmnopqrstu.sty", std::string(300, 'a') + ".sty", "../wil.sty", "..\\wil.sty", "a/../wil.sty",
        "audio" + std::string(120, '/') + "../wil.sty", "x\\wil.sty", "/etc/passwd", "C:\\gta2\\data\\wil.sty", "\\\\host\\share\\wil.sty",
        "wil.sty.sty", "wil..sty", "wil sty.sty", "w\x01il.sty", "wil\x1b[2J.sty", std::string("wi\0l.sty", 8), "wil.sty\n", "wil.gmp",
        "wil.st", "wil", "w\xe9l.sty", "~/wil.sty", "wil:x.sty"};
    for (const std::string& name : hostile)
    {
        CHECK(!net::BareFileName(name, ".sty"));
    }
    for (const char* name : {"", "..", ".", "../x", "a/b", "a\\b", "/x", "a.mmp", "abcdefghijklmnopqrstu", "a\x7f"})
    {
        CHECK(!net::BareFileName(name, ""));
    }
    CHECK(net::BadMapName("mp1-6p", "MP1-comp.gmp", "wil.sty", "MP1-6P.scr").empty());
    CHECK(net::BadMapName("../mp1-6p", "MP1-comp.gmp", "wil.sty", "MP1-6P.scr") == "map");
    CHECK(net::BadMapName("mp1-6p", "../MP1-comp.gmp", "wil.sty", "MP1-6P.scr") == "gmp");
    CHECK(net::BadMapName("mp1-6p", "MP1-comp.gmp", std::string(70, 'A') + "/../wil.sty", "MP1-6P.scr") == "sty");
    CHECK(net::BadMapName("mp1-6p", "MP1-comp.gmp", "wil.sty", "x//////../ste.scr") == "scr");
    CHECK(net::BadMapName("mp1-6p", "MP1-comp.gmp", "wil.sty", "MP1-6P.sty") == "scr");
    // In a welcome as it comes off the wire, the vote's maps too
    net::Welcome w;
    w.players = 2;
    w.map = TestManifest("mp1-6p", "MP1-comp.gmp", "wil.sty", "MP1-6P.scr");
    w.maps = {w.map, TestManifest("res-6p", "bil.gmp", "bil.sty", "res-6P.scr")};
    net::BitWriter bw;
    net::WriteWelcome(bw, w);
    net::BitReader br(bw.Data().data(), bw.ByteCount());
    net::Welcome got;
    CHECK(br.Bits(8) == net::kMsgWelcome && net::ReadWelcome(br, got) && net::BadMapName(got).empty());
    w.maps.push_back(TestManifest("../../../../home/x/.ssh/id_ed25519", "a.gmp", "a.sty", "a.scr"));
    CHECK(net::BadMapName(w).compare(0, 11, "vote map 3:") == 0);
    w.maps.pop_back();
    w.map.files[net::kMapScr].name = "../MP1-6P.scr";
    CHECK(!net::BadMapName(w).empty());
}

// Map downloads (core/map_files.cpp): the hash, the manifest's caps, a client's requests and a server's turns
void TestMapDownloads()
{
    CHECK(net::HashBytes("abc", 3).Hex() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(net::HashBytes("", 0).Hex() == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    std::string million(1000000, 'a');
    net::Sha256Hasher h;
    for (size_t i = 0; i < million.size(); i += 777) // pieces across the 64-byte blocks
    {
        h.Update(million.data() + i, std::min<size_t>(777, million.size() - i));
    }
    CHECK(h.Final().Hex() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    net::MapManifest m = TestManifest("tiny-10p", "MP1-comp.gmp", "bil.sty", "tiny-10p.scr");
    CHECK(net::BadManifest(m).empty());
    const net::Sha256 id = m.Id();
    net::MapManifest other = m;
    other.files[net::kMapScr].hash.b[31] ^= 1; // same names, another script: another map
    CHECK(other.Id() != id && m.Id() == id);
    other = m;
    other.files[net::kMapSty].size = net::kMaxMapFileBytes + 1;
    CHECK(!net::BadManifest(other).empty());
    other = m;
    for (net::MapFile& f : other.files)
    {
        f.size = net::kMaxMapFileBytes; // each within its cap, too much together
    }
    CHECK(!net::BadManifest(other).empty());
    for (const char* bad : {"../x.gmp", "x.sty", "a/b.gmp", ""})
    {
        other = m;
        other.files[net::kMapGmp].name = bad;
        CHECK(!net::BadManifest(other).empty());
    }

    // The messages: a hello's map, a map info, a request, a chunk (one past kChunkBytes refused)
    net::Hello hello;
    hello.name = "me";
    hello.map = id;
    net::BitWriter hw;
    net::WriteHello(hw, hello);
    net::BitReader hr(hw.Data().data(), hw.ByteCount());
    net::Hello hgot;
    CHECK(hr.Bits(8) == net::kMsgHello && net::ReadHello(hr, hgot) && hgot.map == id);
    net::MapInfo info;
    info.map = m;
    info.downloads = false;
    net::BitWriter iw;
    net::WriteMapInfo(iw, info);
    net::BitReader ir(iw.Data().data(), iw.ByteCount());
    net::MapInfo igot;
    CHECK(ir.Bits(8) == net::kMsgMapInfo && net::ReadMapInfo(ir, igot) && igot.map == m && !igot.downloads);
    net::BitWriter rw;
    net::WriteFileRequest(rw, id, 123456);
    net::BitReader rr(rw.Data().data(), rw.ByteCount());
    net::Sha256 rhash;
    uint32_t roffset = 0;
    CHECK(rr.Bits(8) == net::kMsgFileRequest && net::ReadFileRequest(rr, rhash, roffset) && rhash == id && roffset == 123456);
    for (uint32_t size : {0u, 1u, net::kChunkBytes, net::kChunkBytes + 1})
    {
        std::vector<uint8_t> data(size, 0x5A);
        net::BitWriter cw;
        net::WriteFileChunk(cw, id, 32768, data.data(), size);
        net::BitReader cr(cw.Data().data(), cw.ByteCount());
        net::FileChunk c;
        CHECK(cr.Bits(8) == net::kMsgFileChunk);
        CHECK(net::ReadFileChunk(cr, c) == (size <= net::kChunkBytes));
        CHECK(size > net::kChunkBytes || (c.hash == id && c.offset == 32768 && c.data == data));
    }

    // A client: two files, one half there already; four requests in flight, the chunks in order
    net::FileFetch fetch;
    net::FileFetch::Want a, b;
    a.hash = net::HashBytes("a", 1);
    a.size = 40000;
    a.have = 20000;
    b.hash = net::HashBytes("b", 1);
    b.size = 100;
    fetch.Start({a, b});
    std::vector<std::pair<net::Sha256, uint32_t>> asked = fetch.NextRequests();
    CHECK(asked.size() == 3 && asked[0].second == 20000 && asked[1].second == 20000 + net::kChunkBytes && asked[2].first == b.hash);
    CHECK(fetch.NextRequests().empty());
    CHECK(fetch.OnChunk(a.hash, 20000 + net::kChunkBytes, net::kChunkBytes) == 0); // out of order
    CHECK(fetch.OnChunk(a.hash, 20000, net::kChunkBytes - 1) == 0); // not the size asked
    CHECK(fetch.OnChunk(a.hash, 20000, net::kChunkBytes) == 1);
    CHECK(fetch.OnChunk(a.hash, 20000 + net::kChunkBytes, 40000 - 20000 - net::kChunkBytes) == 1);
    CHECK(fetch.FileDone(a.hash) && !fetch.FileDone(b.hash) && !fetch.Done());
    CHECK(fetch.OnChunk(b.hash, 0, 0) == -1); // the server doesn't send it
    CHECK(fetch.OnChunk(b.hash, 0, 100) == 1 && fetch.Done() && fetch.Have() == fetch.Total() && fetch.Total() == 40100);

    // A server: a budget of 20 KB a tick for 5 clients, 4 served at once in turn
    net::ChunkTurns turns;
    turns.Configure(20000, 4);
    const auto sizeOf = [&](const net::Sha256& hash) { return hash == a.hash ? 1000000u : 0u; };
    for (uint32_t peer = 1; peer <= 5; peer++)
    {
        for (uint32_t k = 0; k < 9; k++)
        {
            CHECK(turns.Request(peer, a.hash, k * net::kChunkBytes) == (k < net::kMaxQueuedRequests));
        }
    }
    uint64_t sent = 0;
    std::set<uint32_t> served;
    for (int tick = 0; tick < 20; tick++) // 24 chunks of the first four's 32
    {
        for (const net::ChunkTurns::Send& c : turns.Tick(sizeOf))
        {
            sent += c.length;
            served.insert(c.peer);
            CHECK(c.length == net::kChunkBytes && c.peer != 5);
        }
    }
    CHECK(sent <= 20 * 20000 + 4 * net::kChunkBytes && sent >= 20 * 20000 - net::kChunkBytes && served.size() == 4);
    turns.Forget(1);
    turns.Request(6, b.hash, 0); // unknown to the server: an empty chunk, at no cost
    bool five = false, six = false;
    for (int tick = 0; tick < 200; tick++)
    {
        for (const net::ChunkTurns::Send& c : turns.Tick(sizeOf))
        {
            five = five || c.peer == 5;
            six = six || (c.peer == 6 && c.length == 0);
            CHECK(c.peer != 1);
        }
    }
    CHECK(five && six && turns.Waiting() == 0);
}

// Network text to print: printable ASCII kept, anything else (escape sequences, controls, high bytes) a '?'
void TestPrintable()
{
    CHECK(net::Printable("hello, world ~!") == "hello, world ~!");
    CHECK(net::Printable("") == "");
    CHECK(net::Printable("\x1b]52;c;ZXZpbA==\x07") == "?]52;c;ZXZpbA==?");
    CHECK(net::Printable("\x1b[2Jtitle\r\n\t\x7f") == "?[2Jtitle????");
    CHECK(net::Printable(std::string("a\0b", 3)) == "a?b");
    CHECK(net::Printable("caf\xc3\xa9 \x9b") == "caf?? ?");
}
} // namespace

// A message cut into parts and put together again, in any order, is the message
void TestParts()
{
    for (size_t size = 1; size < 6 * net::MaxPayload(); size += 997)
    {
        std::vector<uint8_t> message(size);
        for (size_t i = 0; i < size; i++)
        {
            message[i] = (uint8_t)Rand();
        }
        std::vector<std::vector<uint8_t>> parts;
        net::WriteSnapshotParts(message, 1234, parts);
        CHECK(parts.size() == (size + net::MaxPayload() - net::kPartHeader - 1) / (net::MaxPayload() - net::kPartHeader));
        std::vector<std::vector<uint8_t>> pieces(parts.size());
        for (size_t k = parts.size(); k-- > 0;) // backwards
        {
            CHECK(parts[k].size() <= net::MaxPayload());
            net::BitReader r(parts[k].data(), parts[k].size());
            CHECK(r.Bits(8) == net::kMsgSnapshotPart);
            uint32_t tick = 0;
            int index = 0, count = 0;
            CHECK(net::ReadSnapshotPart(r, &tick, &index, &count, pieces[k]));
            CHECK(tick == 1234 && index == (int)k && count == (int)parts.size());
        }
        std::vector<uint8_t> whole;
        for (size_t k = 0; k < pieces.size(); k++)
        {
            whole.insert(whole.end(), pieces[k].begin(), pieces[k].end());
        }
        CHECK(whole == message);
    }
}

// EntryBits is a one-entity WriteDelta: new, unchanged, a few fields changed, another type under the id
void TestEntryBits()
{
    const net::Schema s = TestSchema();
    for (int i = 0; i < 3000; i++)
    {
        const uint8_t type = (uint8_t)(Rand() % 3);
        const net::EntityState to = Entity(1 + Rand() % 100000, type, s);
        net::EntityState from = to;
        const int kind = (int)(Rand() % 4);
        if (kind == 1)
        {
            for (int k = (int)(Rand() % 4); k >= 0; k--)
            {
                from.f[Rand() % s.types[type].fields.size()] ^= (int32_t)(1 + Rand() % 7);
            }
        }
        else if (kind == 2)
        {
            from = Entity(to.id, (uint8_t)((type + 1) % 3), s);
        }
        net::Snapshot a, b;
        if (kind != 3)
        {
            a.entities.push_back(from);
        }
        b.entities.push_back(to);
        net::BitWriter w;
        net::WriteDelta(w, s, a, b);
        CHECK(net::EntryBits(s, kind == 3 ? NULL : &from, to) == w.BitCount());
    }
}

// A server's maps without --maps or --map: the most players' .mmp of each map (its .gmp and .sty), by name
void TestOneOfEachMap()
{
    const std::vector<net::MapChoice> maps = {{"res-2p", "ste.gmp", "ste.sty", 2}, {"Industrial-6P", "bil-multi.gmp", "bil.sty", 6},
                                              {"res-6p", "STE.gmp", "ste.sty", 6}, {"custom", "ste.gmp", "other.sty", 4},
                                              {"Industrial-5P", "bil-multi.gmp", "bil.sty", 5}, {"res-6b", "ste.gmp", "ste.sty", 6}};
    const std::vector<size_t> each = net::OneOfEachMap(maps);
    CHECK(each.size() == 3 && each[0] == 3 && each[1] == 1 && each[2] == 5);
    CHECK(net::OneOfEachMap({}).empty());
}

// The players a map is made for: the test map's script (testdata/tiny-10p.scr, scripts/mis2scr.py) has 10 PLAYER_PEDs
void TestMapPlayers()
{
    FILE* f = fopen(NET_TESTDATA "/tiny-10p.scr", "rb");
    CHECK(f);
    std::vector<uint8_t> scr(100000);
    const size_t n = fread(scr.data(), 1, scr.size(), f);
    fclose(f);
    CHECK(net::ScriptPlayerPeds(scr.data(), n) == 10);
    CHECK(net::ScriptPlayerPeds(scr.data(), 1000) == -1);
    CHECK(net::MapPlayers(10, 0) == 10 && net::MapPlayers(6, 0) == 6 && net::MapPlayers(6, 4) == 4 && net::MapPlayers(6, 8) == 6);
    CHECK(net::MapPlayers(net::kMaxPlayers + 2, 0) == net::kMaxPlayers && net::MapPlayers(0, 6) == 0);
    // A map's restart zones: a ZONE chunk after another chunk, with a restart zone, a navigation one and another restart
    std::vector<uint8_t> gmp = {'G', 'B', 'M', 'P', 0xF4, 0x01, 'U', 'M', 'A', 'P', 3, 0, 0, 0, 1, 2, 3};
    const uint8_t zones[] = {16, 1, 2, 3, 4, 2, 'r', '1', 1, 5, 5, 1, 1, 0, 16, 9, 9, 2, 2, 3, 'a', 'b', 'c'};
    const uint8_t header[] = {'Z', 'O', 'N', 'E', sizeof(zones), 0, 0, 0};
    std::vector<uint8_t> two = gmp;
    two.insert(two.end(), header, header + sizeof(header));
    two.insert(two.end(), zones, zones + sizeof(zones));
    CHECK(net::GmpRestartZones(two.data(), two.size()) == 2);
    std::vector<uint8_t> none = gmp; // no ZONE chunk, or only other zones: not playable
    CHECK(net::GmpRestartZones(none.data(), none.size()) == 0);
    const size_t first = gmp.size() + sizeof(header);
    two[first] = 0;
    two[first + 14] = 1;
    CHECK(net::GmpRestartZones(two.data(), two.size()) == 0);
    CHECK(net::GmpRestartZones(two.data(), two.size() - 1) == -1); // a chunk past the end
    CHECK(net::GmpRestartZones(scr.data(), n) == -1 && net::GmpRestartZones(NULL, 0) == -1);
    printf("map players ok\n");
}

// A test world: ground at level 2 but for the blocks in <holes> (none) and <roofs> (level 5)
struct TestWorld : net::SpawnWorld
{
    std::vector<std::pair<int, int>> holes, roofs;
    static bool In(const std::vector<std::pair<int, int>>& v, int x, int y)
    {
        for (const auto& b : v)
        {
            if (b.first == x && b.second == y)
            {
                return true;
            }
        }
        return false;
    }
    bool Ground(int x, int y, int* z) const override
    {
        *z = In(roofs, x, y) ? 5 : 2;
        return !In(holes, x, y);
    }
};

// The blocks of <zone> in the order SpawnBlock takes them: every block of each ring's square from the centre, row by row,
// kept when on the ring, in the zone and with ground at the level of the first one
std::vector<std::pair<int, int>> RingOrder(const net::SpawnZone& zone, const TestWorld& w)
{
    std::vector<std::pair<int, int>> order;
    const int cx = zone.x + (zone.w >> 1), cy = zone.y + (zone.h >> 1);
    const int rings = zone.w > zone.h ? zone.w : zone.h;
    int base = -1;
    for (int r = 0; r <= rings; r++)
    {
        for (int by = cy - r; by <= cy + r; by++)
        {
            for (int bx = cx - r; bx <= cx + r; bx++)
            {
                const bool ring = by == cy - r || by == cy + r || bx == cx - r || bx == cx + r;
                const bool inside = bx >= zone.x && bx < zone.x + zone.w && by >= zone.y && by < zone.y + zone.h;
                int bz = 0;
                if (ring && inside && w.Ground(bx, by, &bz) && (base < 0 ? (base = bz) : base) == bz)
                {
                    order.push_back({bx, by});
                }
            }
        }
    }
    return order;
}

// The extra players' looks, and their start blocks: apart, in the zone, the next zone once it is full
void TestSpawnSpots()
{
    uint32_t used = 1u << 0 | 1u << 6 | 1u << 9; // the script's: police, the blond redneck (the red-head's colours), Krishna
    CHECK(net::FreeLook(&used) == 7 && net::FreeLook(&used) == 8 && net::FreeLook(&used) == 10);
    for (int i = 0; i < 4; i++)
    {
        net::FreeLook(&used);
    }
    CHECK(used == (1u << 0 | 1u << 6 | 0x7F80u) && net::FreeLook(&used) == 0);
    uint32_t none = 0;
    CHECK(net::FreeLook(&none) == 0 && net::FreeLook(&none) == 5 && none == 0x21u);

    const std::vector<net::SpawnZone> zones = {{10, 20, 3, 3}, {50, 60, 1, 1}};
    TestWorld w;
    int x = 0, y = 0, z = 0;
    CHECK(net::SpawnBlock(zones, 0, 0, w, &x, &y, &z) && x == 11 && y == 21 && z == 2); // slot 0: the centre, as the game's
    // Slots 0-9: the zone's 9 blocks, the nearest first, then the next zone; slot 10 round again from the first
    std::vector<std::pair<int, int>> got;
    for (int slot = 0; slot < 10; slot++)
    {
        CHECK(net::SpawnBlock(zones, 0, slot, w, &x, &y, &z));
        CHECK(!TestWorld::In(got, x, y));
        const bool first = x >= 10 && x < 13 && y >= 20 && y < 23;
        CHECK(slot < 9 ? first : x == 50 && y == 60);
        CHECK(slot == 0 || slot >= 9 || (x - 11) * (x - 11) + (y - 21) * (y - 21) >= 1);
        got.push_back({x, y});
    }
    CHECK(net::SpawnBlock(zones, 0, 10, w, &x, &y, &z) && x == 11 && y == 21);
    CHECK(net::SpawnBlock(zones, 0, 13, w, &x, &y, &z) && x == got[3].first && y == got[3].second);
    CHECK(net::SpawnBlock(zones, 1, 1, w, &x, &y, &z) && x == 11 && y == 21); // from the second zone, wrapping
    CHECK(net::SpawnBlock(zones, 0, -1, w, &x, &y, &z) && x == 11 && y == 21);
    // A hole at the centre: the level of the first block with ground; a roof in the zone is skipped
    TestWorld w2;
    w2.holes = {{11, 21}};
    CHECK(net::SpawnBlock(zones, 0, 0, w2, &x, &y, &z) && x == 10 && y == 20 && z == 2);
    TestWorld w3;
    w3.roofs = {{10, 20}};
    CHECK(net::SpawnBlock(zones, 0, 1, w3, &x, &y, &z) && x == 11 && y == 20 && z == 2);
    // The next zone first, wrapping; out of range: the first
    CHECK(net::SpawnBlock(zones, 1, 0, w2, &x, &y, &z) && x == 50 && y == 60);
    CHECK(net::SpawnBlock(zones, 7, 0, w2, &x, &y, &z) && x == 10 && y == 20);
    CHECK(!net::SpawnBlock(std::vector<net::SpawnZone>(), 0, 0, w2, &x, &y, &z));
    TestWorld bare;
    bare.holes = {{50, 60}};
    CHECK(!net::SpawnBlock({{50, 60, 1, 1}}, 0, 3, bare, &x, &y, &z));
    // Odd, even, flat and one-block zones, with holes and roofs: slot i on the i-th block in ring order
    const std::vector<net::SpawnZone> shapes = {{3, 4, 1, 1}, {3, 4, 2, 2}, {3, 4, 5, 5}, {3, 4, 6, 3}, {3, 4, 1, 7}, {3, 4, 8, 2}, {0, 0, 4, 9}};
    for (const net::SpawnZone& shape : shapes)
    {
        for (int seed = 0; seed < 4; seed++)
        {
            TestWorld t;
            for (int by = shape.y; by < shape.y + shape.h; by++)
            {
                for (int bx = shape.x; bx < shape.x + shape.w; bx++)
                {
                    const int k = (bx * 7 + by * 13 + seed * 5) % 9;
                    if (seed && k == 0)
                    {
                        t.holes.push_back({bx, by});
                    }
                    else if (seed && k == 1)
                    {
                        t.roofs.push_back({bx, by});
                    }
                }
            }
            const std::vector<std::pair<int, int>> want = RingOrder(shape, t);
            for (size_t i = 0; i < want.size() * 2; i++)
            {
                CHECK(net::SpawnBlock({shape}, 0, (int)i, t, &x, &y, &z) && x == want[i % want.size()].first && y == want[i % want.size()].second);
            }
        }
    }
    // The zone whose nearest other player is farthest, the first in turn among equals
    const std::vector<net::SpawnZone> four = {{10, 10, 2, 2}, {50, 10, 2, 2}, {10, 50, 2, 2}, {50, 50, 2, 2}};
    CHECK(net::SafeZone(four, 0, {}) == 0);
    CHECK(net::SafeZone(four, 2, {}) == 2);
    CHECK(net::SafeZone(four, 0, {{100, 100}}) == 0); // the farthest
    CHECK(net::SafeZone(four, 0, {{13, 11}}) == 3); // 1 block from zone 0
    CHECK(net::SafeZone(four, 1, {{13, 11}, {51, 20}}) == 2);
    CHECK(net::SafeZone(four, 0, {{11, 11}, {51, 11}, {11, 51}, {45, 45}}) == 3);
    CHECK(net::SafeZone(four, 2, {{31, 31}}) == 2); // as far from every zone: the first in turn
    printf("spawn spots ok\n");
}

// The cars' order: the pool's, but a car close in front of one moving at it, and moving away from it, goes first
void TestCarOrder()
{
    std::vector<int> order;
    std::vector<net::CarMotion> cars = {{10, 10, 0.25f, 0}, {11.3f, 10, 0.25f, 0}, {40, 40, 0, 0}};
    CHECK(net::CarOrder(cars, order) && order == std::vector<int>({1, 0, 2})); // the follower after the car it chases
    cars[0].vx = -0.25f;
    CHECK(!net::CarOrder(cars, order) && order == std::vector<int>({0, 1, 2})); // driving apart
    cars = {{10, 10, 0.25f, 0}, {11.3f, 10, -0.25f, 0}};
    CHECK(!net::CarOrder(cars, order)); // head on: either way
    cars = {{10, 10, 0.25f, 0}, {14, 10, 0.25f, 0}};
    CHECK(!net::CarOrder(cars, order)); // too far apart
    cars = {{10, 10, 0, 0.2f}, {10, 11.2f, 0, 0.2f}, {10, 12.4f, 0, 0.2f}, {30, 30, 0.1f, 0}};
    CHECK(net::CarOrder(cars, order) && order == std::vector<int>({2, 1, 0, 3})); // a convoy, its head first
    cars = {{10, 10, 0.2f, 0.2f}, {11, 10, 0.2f, -0.2f}, {11, 9, -0.2f, -0.2f}, {10, 9, -0.2f, 0.2f}};
    CHECK(net::CarOrder(cars, order) && order.size() == 4); // a ring: each one once
    printf("car order ok\n");
}

// <file>'s last 4 bytes set so that its CRC-32 is <crc>, by running the CRC backwards from <crc>
void ForceCrc(std::vector<uint8_t>& file, uint32_t crc)
{
    uint32_t table[256];
    for (uint32_t i = 0; i < 256; i++)
    {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
        {
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
    }
    const uint32_t before = ~net::Crc32(file.data(), file.size() - 4);
    uint32_t t = ~crc;
    for (int n = 0; n < 4; n++)
    {
        uint32_t k = 0;
        while (table[k] >> 24 != t >> 24)
        {
            k++;
        }
        t = ((t ^ table[k]) << 8) | k;
    }
    t ^= before;
    memcpy(&file[file.size() - 4], &t, 4);
}

uint32_t WriteAndFix(const std::vector<uint8_t>& file, uint8_t* data)
{
    const char* path = "test_cd_scripts.scr";
    FILE* f = fopen(path, "wb");
    CHECK(f && fwrite(file.data(), 1, file.size(), f) == file.size());
    fclose(f);
    const uint32_t crc = CdScripts::Fix(path, data);
    remove(path);
    return crc;
}

void TestCdScripts()
{
    struct Row
    {
        uint32_t cd, freeware, generator;
    };
    const Row rows[] = {{0x08EA64EB, 0x93AB6BC9, 0x2AD4}, {0xEEC14D32, 0xBDADCD12, 0x2AF0}, {0x5250B2E2, 0x221DB4C4, 0x2B0C},
                        {0x1C8D0F49, 0xB69AC4CB, 0x2B28}, {0x5C8D77BB, 0x88F9DFB3, 0x2B44}};
    std::vector<uint8_t> file(82656);
    for (size_t i = 0; i < file.size(); i++)
    {
        file[i] = (uint8_t)Rand();
    }
    std::vector<uint8_t> data(65536, 0xAA);
    const uint32_t plain = net::Crc32(file.data(), file.size());
    CHECK(WriteAndFix(file, data.data()) == plain);
    CHECK(data == std::vector<uint8_t>(65536, 0xAA));
    CHECK(CdScripts::Fix("no such file", data.data()) == 0);
    for (const Row& r : rows)
    {
        ForceCrc(file, r.cd);
        CHECK(net::Crc32(file.data(), file.size()) == r.cd);
        std::vector<uint8_t> fixed = data;
        CHECK(WriteAndFix(file, NULL) == r.freeware);
        CHECK(WriteAndFix(file, fixed.data()) == r.freeware);
        const uint8_t* g = &fixed[r.generator];
        CHECK(g[2] == 32 && g[0x1A] == 237 && g[0x20] == 0 && g[0x48 + 0x1A] == 235 && g[0x48 + 0x20] == 1);
        size_t changed = 0;
        for (size_t i = 0; i < fixed.size(); i++)
        {
            changed += fixed[i] != data[i];
        }
        CHECK(changed == 5);
    }
}

// The coordinator's answers, and every truncation and corruption of them: refused, never read past their end (ASan)
void TestListJson()
{
    const std::string list = "[{\"name\": \"Sunday \\\"game\\\"\", \"map\": \"downtown-6p\", \"players\": 3, \"max\": 6, "
                             "\"version\": \"v0.9.0-abc1234\", \"address\": \"203.0.113.5:27920\", "
                             "\"region\": \"\", \"password\": true, \"mode\": \"tag\"},\n {\"name\":\"B\",\"password\":false}]";
    std::vector<net::ListedGame> games;
    CHECK(net::ParseListedGames(list, &games) && games.size() == 2);
    CHECK(games[0].name == "Sunday \"game\"" && games[0].map == "downtown-6p" && games[0].players == 3 && games[0].max == 6);
    CHECK(games[0].address == "203.0.113.5:27920" && games[0].password && !games[1].password);
    CHECK(games[0].mode == "tag" && games[1].mode.empty());
    CHECK(net::ParseListedGames("[]", &games) && games.empty());
    CHECK(net::ParseListedGames(" [ ] ", &games) && games.empty());
    CHECK(games[0].version == "v0.9.0-abc1234");
    // A value of another type is tolerated: a number or a literal kept as text, an object or an array as nothing
    CHECK(net::ParseListedGames("[{\"map\": 1e300, \"name\": true, \"address\": null, \"version\": [1], \"mode\": {}, \"players\": \"3\", "
                                "\"max\": 6.9, \"password\": \"true\"}]",
                                &games));
    const net::ListedGame& g = games[0];
    CHECK(g.map == "1e+300" && g.name == "true" && g.address == "null" && g.version.empty() && g.mode.empty() && g.players == 3 && g.max == 6 &&
          g.password);
    for (size_t n = 0; n < list.size(); n++)
    {
        // Each truncation in a buffer of its own size, so reading past its end is caught
        const std::string cut = list.substr(0, n);
        CHECK(!net::ParseListedGames(cut, &games));
    }
    const char* bad[] = {"", "[", "[{", "[{\"", "[{\"a\"", "[{\"a\":", "[{\"a\":\"", "[{\"a\":1", "[{\"a\":1,", "{", "<html>",
                         "[1]", "[{\"a\\", "[{\"a\":\"\\u12"};
    for (const char* b : bad)
    {
        CHECK(!net::ParseListedGames(b, &games));
    }
    // A hostile list: 4 MB of games, a long name, control and high bytes. 256 games and 64 printable bytes are kept
    std::string flood = "[";
    while (flood.size() < (4u << 20))
    {
        flood += "{},";
    }
    flood += "{}]";
    CHECK(net::ParseListedGames(flood, &games) && games.size() == 256);
    // One game of 4 MB of values would take 40 times that in nodes: refused
    std::string deep = "[{\"tags\": [";
    while (deep.size() < (4u << 20))
    {
        deep += "1,";
    }
    deep += "1]}]";
    CHECK(!net::ParseListedGames(deep, &games));
    CHECK(net::ParseListedGames("[{\"name\":\"" + std::string(100000, 'W') + "\",\"map\":\"a\x01\x1b\xff\\u0007b\"}]", &games));
    CHECK(games.size() == 1 && games[0].name == std::string(64, 'W') && games[0].map == "a????b");
    // Fields a later coordinator may add, objects and arrays, are skipped
    CHECK(net::ParseListedGames("[{\"tags\": [\"a]\", {\"b\": [1, {}]}], \"name\": \"N\", \"extra\": {\"x\": \"}\"}, \"max\": 4}]", &games));
    CHECK(games.size() == 1 && games[0].name == "N" && games[0].max == 4);
    CHECK(!net::ParseListedGames("[{\"tags\": [1, 2}", &games) && !net::ParseListedGames("[{\"tags\": {\"a\": \"}", &games));
    for (int i = 0; i < 20000; i++)
    {
        std::string noisy = list;
        noisy[Rand() % noisy.size()] = (char)(Rand() % 128);
        noisy.resize(Rand() % (noisy.size() + 1));
        net::ParseListedGames(noisy, &games);
    }
}

int main()
{
    TestBits();
    printf("bitstream ok\n");
    fflush(stdout);
    TestDelta();
    TestEntryBits();
    printf("snapshot deltas ok\n");
    TestParts();
    printf("snapshot parts ok\n");
    fflush(stdout);
    TestMessages();
    TestPasswordTries();
    TestCommandBudget();
    TestCrc();
    TestNames();
    TestFileNames();
    TestPrintable();
    TestMapDownloads();
    TestMapPlayers();
    TestOneOfEachMap();
    TestSpawnSpots();
    TestCarOrder();
    TestCdScripts();
    TestListJson();
    printf("messages ok\n");
    printf("net core tests passed\n");
    return 0;
}
