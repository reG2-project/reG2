// libFuzzer target for what the game reads from the coordinator and other servers: the HTTP API's JSON
// (core/list_json.cpp) and the UDP messages (session/coordinator_wire.hpp). Not part of the CMake build:
//   clang -g -O1 -fsanitize=fuzzer-no-link,address,undefined -Iport/3rdParty/monocypher -c port/3rdParty/cjson/cJSON.c \
//     port/3rdParty/monocypher/monocypher.c port/3rdParty/monocypher/optional/monocypher-ed25519.c
//   clang++ -std=c++17 -g -O1 -fsanitize=fuzzer,address,undefined -Iport/net -Iport/3rdParty/cjson -Iport/3rdParty/monocypher \
//     -Iport/3rdParty/monocypher/optional port/net/tests/fuzz_coordinator.cpp port/net/core/list_json.cpp cJSON.o \
//     monocypher.o monocypher-ed25519.o -o fuzz_coordinator
//   ./fuzz_coordinator -max_total_time=180 corpus/
// The first byte picks the parser. Seeds: the vectors of port/net/testdata/coordinator_wire.txt, after a byte 1.
#include "core/list_json.hpp"
#include "session/coordinator_wire.hpp"
#include <stdlib.h>
#include <string>

using namespace net;
using namespace net::wire;

namespace
{
void Check(bool ok)
{
    if (!ok)
    {
        abort();
    }
}

bool Printable(const std::string& s, size_t max)
{
    for (char c : s)
    {
        if (c < 0x20 || c > 0x7E)
        {
            return false;
        }
    }
    return s.size() <= max;
}

void CheckGame(const ListedGame& g)
{
    for (const std::string* s : {&g.name, &g.map, &g.version, &g.code, &g.address, &g.mode})
    {
        Check(Printable(*s, 64));
    }
}

void Wire(const uint8_t* data, size_t size)
{
    Ack ack;
    if (ParseAck(data, size, &ack))
    {
        Check(ack.code.size() == kCodeSize && ValidCode((const uint8_t*)ack.code.data()));
    }
    uint32_t nonce;
    uint8_t cookie[8];
    ParseCookie(data, size, &nonce, cookie);
    PunchReply reply;
    if (ParsePunchReply(data, size, &reply))
    {
        Check(reply.lan.size() <= kLanMax);
        for (const RawAddress& a : reply.lan)
        {
            Check(IsPrivate(a.host));
        }
    }
    const uint8_t token[8] = {31, 32, 33, 34, 35, 36, 37, 38}; // the golden vectors'
    std::vector<RawAddress> to;
    uint32_t seq = 0;
    if (ParsePunchTo(data, size, token, 0, &to, &seq))
    {
        Check(seq > 0 && !to.empty() && to.size() <= 1 + kLanMax);
        Check(!ParsePunchTo(data, size, token, seq, &to, &seq)); // never twice
    }
    // session/listing.cpp's ParseInfo, which needs ENet to link: its reads, as there
    if (Type(data, size) == kInfo && size >= 12)
    {
        const uint8_t* p = data + 12;
        const uint8_t* end = data + size;
        std::string name, map, build;
        if (GetString(p, end, &name) && GetString(p, end, &map) && GetString(p, end, &build))
        {
            Check(p <= end && Printable(name, 255) && Printable(map, 255) && Printable(build, 255));
        }
    }
    if (size >= 1)
    {
        LanCount(data, data + size, kLanMax);
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1)
    {
        return 0;
    }
    const uint8_t pick = data[0];
    data++, size--;
    if (pick & 1)
    {
        // A heap copy of exactly the datagram's bytes, so ASan sees any read past them
        std::vector<uint8_t> copy(data, data + size);
        Wire(copy.data(), copy.size());
        return 0;
    }
    const std::string body((const char*)data, size);
    std::vector<ListedGame> games;
    if (ParseListedGames(body, &games))
    {
        Check(games.size() <= 256);
        for (const ListedGame& g : games)
        {
            CheckGame(g);
        }
    }
    ListedGame game;
    if (ParseListedGame(body, &game))
    {
        CheckGame(game);
    }
    return 0;
}
