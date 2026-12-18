// port/net map check tests (ctest): small valid maps, styles and scripts, each broken in the ways the checks refuse, and
// random damage to them that the checks themselves must read safely. GTA2_TEST_DATA=<a game's data folder> also checks
// its .gmp, .sty and .scr files, which must all pass. And the script's object slots on 64-bit targets.
#include "check.hpp"
#include "../core/map_check.hpp"
#include "../../src/ptr_slot.hpp"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

namespace
{
typedef std::vector<uint8_t> Bytes;

unsigned gSeed = 1;
uint32_t Rand()
{
    gSeed = gSeed * 1103515245u + 12345u;
    return (gSeed >> 8) ^ (gSeed << 13);
}

void Put16(Bytes& b, uint32_t v)
{
    b.push_back((uint8_t)v);
    b.push_back((uint8_t)(v >> 8));
}

void Put32(Bytes& b, uint32_t v)
{
    Put16(b, v & 0xFFFF);
    Put16(b, v >> 16);
}

void Set16(Bytes& b, size_t at, uint32_t v)
{
    b[at] = (uint8_t)v;
    b[at + 1] = (uint8_t)(v >> 8);
}

void Set32(Bytes& b, size_t at, uint32_t v)
{
    Set16(b, at, v & 0xFFFF);
    Set16(b, at + 2, v >> 16);
}

void AddChunk(Bytes& file, const char* type, const Bytes& data)
{
    file.insert(file.end(), type, type + 4);
    Put32(file, (uint32_t)data.size());
    file.insert(file.end(), data.begin(), data.end());
}

Bytes Header(const char* magic, uint16_t version)
{
    Bytes b(magic, magic + 4);
    Put16(b, version);
    return b;
}

// Where a chunk's data starts in a file
size_t At(const Bytes& file, const char* type)
{
    for (size_t at = 6; at + 8 <= file.size();)
    {
        const uint32_t n = file[at + 4] | file[at + 5] << 8 | file[at + 6] << 16 | (uint32_t)file[at + 7] << 24;
        if (memcmp(&file[at], type, 4) == 0)
        {
            return at + 8;
        }
        at += 8 + n;
    }
    CHECK(false);
    return 0;
}

std::string Gmp(const Bytes& b)
{
    return net::CheckGmp(b.data(), b.size());
}

std::string Sty(const Bytes& b)
{
    return net::CheckSty(b.data(), b.size());
}

std::string Scr(const Bytes& b)
{
    return net::CheckScr(b.data(), b.size());
}

Bytes Zone(uint8_t type, const char* name)
{
    Bytes z = {type, 10, 10, 2, 2, (uint8_t)strlen(name)};
    z.insert(z.end(), name, name + strlen(name));
    return z;
}

std::vector<Bytes> Zones()
{
    return {Zone(16, "start"), Zone(14, "gangA"), Zone(2, "light"), Zone(6, "trak00"), Zone(11, "trak00"),
            Zone(12, "trak00"), Zone(13, "trak00")};
}

// A map of one block, with a zone of each kind the checks look at, a railway's platform, an animation and a light
Bytes ValidGmp(const std::vector<Bytes>& zoneList = Zones())
{
    Bytes file = Header("GBMP", 500);
    Bytes dmap(256 * 256 * 4, 0); // every column at word 0
    Put32(dmap, 2);
    Put32(dmap, 1); // height 1, offset 0
    Put32(dmap, 0); // block 0
    Put32(dmap, 1);
    dmap.resize(dmap.size() + 12, 0);
    AddChunk(file, "DMAP", dmap);
    Bytes zones;
    for (const Bytes& z : zoneList)
    {
        zones.insert(zones.end(), z.begin(), z.end());
    }
    AddChunk(file, "ZONE", zones);
    Bytes anim;
    Put16(anim, 900);
    anim.insert(anim.end(), {4, 0, 2, 0});
    Put16(anim, 10);
    Put16(anim, 11);
    AddChunk(file, "ANIM", anim);
    AddChunk(file, "LGHT", Bytes(16, 1));
    AddChunk(file, "MOBJ", Bytes(6, 1));
    AddChunk(file, "RGEN", Bytes(545 * 16 + 2 * 545 * 8 + 6, 0));
    AddChunk(file, "PSXT", Bytes(3, 7)); // unknown to the loader: skipped
    return file;
}

const uint16_t kSprites[6] = {77, 474, 552, 90, 173, 723};
const uint16_t kRemaps[6] = {37, 53, 6, 1, 15, 9};
const uint16_t kGlyphs[7] = {144, 144, 144, 1, 1, 145, 144};

// A style of the 1999 styles' counts, every sprite 32x34 at the top left of the one page, its tiles last
Bytes ValidSty()
{
    Bytes file = Header("GBST", 700);
    Bytes palb;
    Put16(palb, 992);
    Put16(palb, 2089);
    for (uint16_t r : kRemaps)
    {
        Put16(palb, r);
    }
    AddChunk(file, "PALB", palb);
    Bytes sprb;
    for (uint16_t n : kSprites)
    {
        Put16(sprb, n);
    }
    AddChunk(file, "SPRB", sprb);
    Bytes fonb;
    Put16(fonb, 7);
    for (uint16_t n : kGlyphs)
    {
        Put16(fonb, n);
    }
    AddChunk(file, "FONB", fonb);
    Bytes sprx;
    for (int i = 0; i < 2089; i++)
    {
        Put32(sprx, 0);
        sprx.insert(sprx.end(), {32, 34, 0, 0});
    }
    AddChunk(file, "SPRX", sprx);
    AddChunk(file, "SPRG", Bytes(65536, 0));
    AddChunk(file, "PALX", Bytes(32768, 0));
    AddChunk(file, "PPAL", Bytes(65536, 0));
    Bytes delx = {0, 0, 1, 0};
    Put16(delx, 8);
    AddChunk(file, "DELX", delx);
    Bytes dels = {2, 1, 1, 9}; // a pixel at (2, 1)
    dels.insert(dels.end(), {1, 0, 1, 9}); // and the next one
    AddChunk(file, "DELS", dels);
    Bytes cari = {0, 1, 32, 34, 1, 1, 99, 0, 0, 0, 0, 0, 0, 0}; // model 0, its own sprite, one remap
    cari.insert(cari.end(), {0, 1, 5, 5}); // remap 0; one door
    AddChunk(file, "CARI", cari);
    AddChunk(file, "OBJI", {0, 1});
    AddChunk(file, "RECY", {0, 255});
    Bytes spec;
    Put16(spec, 5);
    Put16(spec, 0);
    for (int i = 0; i < 8; i++)
    {
        Put16(spec, 0);
    }
    AddChunk(file, "SPEC", spec);
    AddChunk(file, "TILE", Bytes(992 * 4096, 0));
    return file;
}

const size_t kStrings = 6000 * 2 + 65536 + 2;

// A script of one command and two strings, the second a mission's
Bytes ValidScr()
{
    Bytes file(kStrings + 5118, 0);
    Set16(file, 2, 8); // command 1 at 8
    Set16(file, 12000 + 8, 1);
    Set16(file, 12000 + 10, 5);
    Bytes strings = {1, 0, 0, 0, 0, 0, 0, 0, 6};
    strings.insert(strings.end(), {'z', 'o', 'n', 'e', 0, 0});
    strings.insert(strings.end(), {2, 0, 0, 0, 21, 0, 0, 0, 10});
    strings.insert(strings.end(), {'m', '1', '.', 'm', 'i', 's', 0, 0, 0, 0});
    Set16(file, kStrings - 2, (uint32_t)strings.size());
    memcpy(&file[kStrings], strings.data(), strings.size());
    return file;
}

void TestGmp()
{
    const Bytes good = ValidGmp();
    CHECK(Gmp(good) == "");
    const size_t dmap = At(good, "DMAP");
    const size_t columns = dmap + 256 * 256 * 4 + 4;
    Bytes b;

    CHECK(Gmp(Bytes(good.begin(), good.end() - 1)) != ""); // truncated
    CHECK(net::CheckGmp(nullptr, 0) != "");
    b = good;
    b[0] = 'X';
    CHECK(Gmp(b) != "");
    b = good;
    b.push_back(0); // a stray byte, short of a chunk header
    CHECK(Gmp(b) != "");
    b = good;
    AddChunk(b, "ZONE", Zone(1, "again"));
    CHECK(Gmp(b) != "");
    b = good;
    Set32(b, dmap - 4, 0x7FFFFFFF); // DMAP's size past the file
    CHECK(Gmp(b) != "");
    b = good;
    Set32(b, dmap + 4 * 1234, 2); // a column word past the column data
    CHECK(Gmp(b) != "");
    b = good;
    Set32(b, dmap + 256 * 256 * 4, 0x20000); // column count
    CHECK(Gmp(b) != "");
    b = good;
    Set32(b, columns + 8, 1000); // block count past the chunk
    CHECK(Gmp(b) != "");
    b = good;
    Set32(b, columns + 4, 1); // a block index past the blocks
    CHECK(Gmp(b) != "");
    b = good;
    b[columns] = 9; // 9 levels
    CHECK(Gmp(b) != "");
    b = good;
    b[columns] = 2; // two blocks in a column of one word
    CHECK(Gmp(b) != "");
    b = good;
    b[columns + 1] = 2; // offset above the height
    CHECK(Gmp(b) != "");
    b = good;
    b[columns] = 0;
    CHECK(Gmp(b) == ""); // an empty column, its first block word still valid
    b = good;
    b[columns + 12 + 11] = 0xFC; // a slope 63 block on top
    CHECK(Gmp(b) != "");

    const size_t zone = At(good, "ZONE");
    b = good;
    b[zone + 5] = 200; // a name past the chunk
    CHECK(Gmp(b) != "");
    std::vector<Bytes> zones = Zones();
    zones[1] = Zone(14, "gan"); // a gang's name shorter than the 4 letters GangPool compares
    CHECK(Gmp(ValidGmp(zones)) != "");
    zones = Zones();
    zones[6] = Zone(13, "trak09"); // a platform without its stop zone
    CHECK(Gmp(ValidGmp(zones)) != "");
    zones = Zones();
    for (int i = 3; i < 7; i++)
    {
        zones[i][6 + 5] = '1'; // platform 1 without a 0
    }
    CHECK(Gmp(ValidGmp(zones)) != "");
    zones = Zones();
    zones[3] = Zone(6, "trak0"); // a platform's name shorter than the 6 letters compared
    CHECK(Gmp(ValidGmp(zones)) != "");
    zones = Zones();
    for (char n = '1'; n <= '5'; n++)
    {
        // platforms 0 to 5 of one track, past the 5 of PublicTransport's station list
        const char name[7] = {'t', 'r', 'a', 'k', '0', n, 0};
        for (uint8_t type : {6, 11, 12, 13})
        {
            zones.push_back(Zone(type, name));
        }
        CHECK((Gmp(ValidGmp(zones)) == "") == (n < '5'));
    }
    zones = Zones();
    for (int i = 1; i <= 100; i++)
    {
        // traffic lights past TrafficLights' 100
        zones.push_back(Zone(2, "light"));
        CHECK((Gmp(ValidGmp(zones)) == "") == (i < 100));
    }
    zones = Zones();
    for (const char* gang : {"gangB", "GANGa", "gang", "abcd", "abce", "abcf", "abcg", "abch", "abci", "abcj", "abck", "abcl"})
    {
        zones.push_back(Zone(14, gang));
    }
    CHECK(Gmp(ValidGmp(zones)) == ""); // 10 gangs: gangA, gangB, GANGa and gang one
    zones.push_back(Zone(14, "abcm"));
    CHECK(Gmp(ValidGmp(zones)) != "");

    const size_t anim = At(good, "ANIM");
    b = good;
    Set16(b, anim, 1024);
    CHECK(Gmp(b) != "");
    b = good;
    b[anim + 4] = 0;
    CHECK(Gmp(b) != ""); // no frames: the records past the chunk's end, and a 0-frame animation
    b = good;
    Set16(b, anim + 6, 992);
    CHECK(Gmp(b) != "");

    const size_t rgen = At(good, "RGEN");
    b = good;
    b[rgen + 16 * 3 + 14] = 255;
    CHECK(Gmp(b) != "");
    b = good;
    Set16(b, rgen + 545 * 32 + 2, 1); // one horizontal segment, between junction 0 and 545
    Set16(b, rgen + 545 * 16 + 2, 545);
    CHECK(Gmp(b) != "");
    b = good;
    Set16(b, rgen + 545 * 32 + 2, 546);
    CHECK(Gmp(b) != "");
    b = good;
    Set32(b, rgen - 4, 545 * 32 + 5); // RGEN's reader reads its size whatever the chunk says
    CHECK(Gmp(b) != "");

    b = good;
    Set32(b, At(good, "LGHT") - 4, 15);
    CHECK(Gmp(b) != "");
    b = good;
    Set32(b, At(good, "MOBJ") - 4, 5);
    CHECK(Gmp(b) != "");
}

void TestSty()
{
    const Bytes good = ValidSty();
    CHECK(Sty(good) == "");
    Bytes b;

    CHECK(Sty(Bytes(good.begin(), good.end() - 1)) != "");
    b = good;
    Set16(b, 4, 600);
    CHECK(Sty(b) != "");

    const size_t palb = At(good, "PALB");
    b = good;
    Set16(b, palb + 4, 36); // fewer car remaps than the game's
    CHECK(Sty(b) != "");
    b = good;
    Set16(b, palb, 16000); // palettes past PALX
    CHECK(Sty(b) != "");
    b = good;
    Set16(b, At(good, "PALX") + 2 * 5000, 64); // a palette past PPAL's one page
    CHECK(Sty(b) != "");

    const size_t sprx = At(good, "SPRX");
    b = good;
    Set32(b, sprx + 8 * 100, 230); // a sprite across its page's right edge
    CHECK(Sty(b) != "");
    b = good;
    Set32(b, sprx + 8 * 100, 230 << 8); // and bottom
    CHECK(Sty(b) != "");
    b = good;
    Set32(b, sprx + 8 * 100, 1 << 16); // on a page SPRG doesn't have
    CHECK(Sty(b) != "");
    b = good;
    b[sprx + 8 * 10 + 4] = 65; // a car sprite wider than its damage mask
    CHECK(Sty(b) != "");
    b = good;
    b[sprx + 8 * 100 + 5] = 0;
    CHECK(Sty(b) != "");
    b = good;
    Set16(b, At(good, "SPRB") + 2, 2000); // more ped sprites than SPRX
    CHECK(Sty(b) != "");

    const size_t fonb = At(good, "FONB");
    b = good;
    Set16(b, fonb, 14);
    CHECK(Sty(b) != "");
    b = good;
    Set16(b, fonb + 2 + 2 * 4, 2); // glyphs no longer SPRB's font count
    CHECK(Sty(b) != "");
    b = good;
    b[sprx + 8 * (2089 - 723 + 433) + 4] = 20; // the large Kanji font's glyph narrower than 32
    CHECK(Sty(b) != "");

    const size_t delx = At(good, "DELX");
    const size_t dels = At(good, "DELS");
    b = good;
    Set16(b, delx, 2089); // deltas of a sprite SPRX doesn't have
    CHECK(Sty(b) != "");
    b = good;
    Set16(b, delx + 4, 9); // past DELS
    CHECK(Sty(b) != "");
    b = good;
    b[dels + 2] = 0; // an empty run
    CHECK(Sty(b) != "");
    b = good;
    b[dels + 2] = 2; // a run past the delta
    CHECK(Sty(b) != "");
    b = good;
    b[dels + 1] = 34; // below the sprite
    CHECK(Sty(b) != "");
    b = good;
    b[dels] = 31; // the second pixel right of the sprite
    CHECK(Sty(b) != "");
    b = good;
    b[delx + 2] = 2; // two deltas, the index past the chunk
    CHECK(Sty(b) != "");

    const size_t cari = At(good, "CARI");
    b = good;
    b[cari + 14 + 1] = 5; // 5 doors
    CHECK(Sty(b) != "");
    b = good;
    b[cari + 14] = 37; // a remap past the car remaps
    CHECK(Sty(b) != "");
    b = good;
    b[cari] = 87;
    CHECK(Sty(b) != "");
    b = good;
    b[cari + 4] = 3; // its doors past the chunk
    CHECK(Sty(b) != "");

    b = good;
    b[At(good, "OBJI") + 1] = 91; // more object sprites than SPRB's
    CHECK(Sty(b) != "");
    b = good;
    b[At(good, "RECY") + 1] = 254;
    CHECK(Sty(b) != "");
    const size_t spec = At(good, "SPEC");
    b = good;
    Set16(b, spec, 1024);
    CHECK(Sty(b) != "");
    b = good;
    Set16(b, spec + 2, 5); // a list longer than the chunk: the loader reads on into TILE's header
    CHECK(Sty(b) != "");
    b = good;
    Set32(b, At(good, "TILE") - 4, 991 * 4096);
    CHECK(Sty(b) != "");
}

void TestScr()
{
    const Bytes good = ValidScr();
    CHECK(Scr(good) == "");
    Bytes b;

    CHECK(Scr(Bytes(good.begin(), good.begin() + kStrings - 1)) != "");
    b = Bytes(good.begin(), good.begin() + kStrings); // no strings
    Set16(b, kStrings - 2, 0);
    CHECK(Scr(b) == "");
    b = good;
    b.push_back(0); // more strings than ScriptManager::Load reads
    CHECK(Scr(b) != "");
    b = good;
    Set16(b, 2 * 77, 65536 - 0x20); // a command whose fields pass the data's end
    CHECK(Scr(b) != "");
    b = good;
    for (int i = 0; i < 301; i++)
    {
        Set16(b, 2 * (100 + i), 1000 + 40 * i); // SaveScriptCounters copies 300 to the save
        Set16(b, 12000 + 1000 + 40 * i + 2, 275);
        CHECK((Scr(b) == "") == (i < 300));
    }
    b = good;
    Set16(b, kStrings - 2, 5119);
    CHECK(Scr(b) != "");
    b = good;
    Set16(b, kStrings - 2, 20); // the second entry cut by the table's end
    CHECK(Scr(b) != "");
    b = good;
    b[kStrings + 9 + 4] = 'x'; // a name without its end
    b[kStrings + 9 + 5] = 'x';
    CHECK(Scr(b) != "");
    b = good;
    b[kStrings + 15 + 9 + 1] = '/'; // a mission path
    CHECK(Scr(b) != "");
    b = good;
    b[kStrings + 15 + 9 + 2] = 0; // a mission name of 2 letters
    CHECK(Scr(b) != "");
}

// Random damage to valid files: the checks must read them without leaving them (run under ASan to see it)
void TestFuzz()
{
    const Bytes files[3] = {ValidGmp(), ValidSty(), ValidScr()};
    std::string (*const checks[3])(const Bytes&) = {Gmp, Sty, Scr};
    // Where the interesting bytes are: before the style's tiles, in the script's strings
    const size_t from[3] = {0, 0, kStrings - 2};
    const size_t to[3] = {files[0].size(), At(files[1], "TILE"), files[2].size()};
    int refused = 0;
    for (int i = 0; i < 6000; i++)
    {
        const int f = i % 3;
        Bytes b = files[f];
        const int flips = 1 + Rand() % 8;
        for (int k = 0; k < flips; k++)
        {
            const size_t at = Rand() % 4 == 0 ? Rand() % b.size() : from[f] + Rand() % (to[f] - from[f]);
            b[at] = Rand() % 3 == 0 ? (uint8_t)(b[at] ^ (1 << Rand() % 8)) : (uint8_t)Rand();
        }
        if (Rand() % 4 == 0)
        {
            b.resize(Rand() % b.size());
        }
        // A copy just its size, so that a read past it is one past the allocation
        const std::vector<uint8_t> exact(b.begin(), b.end());
        refused += checks[f](exact) != "";
    }
    printf("fuzz: %d of 6000 refused\n", refused);
}

struct Ped
{
    int mHealth;
};

struct Car
{
    int mSpeed;
};

// A script's numbers become no object, or only one the game stored as the slot's type
int gMapErrors; // port_MapDataError's calls (the game's is in port/src/net_hooks.cpp)

void TestPtrSlot()
{
    Ped ped;
    Car car;
    PtrSlot32<Ped> pedSlot;
    PtrSlot32<Car> carSlot;
    pedSlot = &ped;
    CHECK(static_cast<Ped*>(pedSlot) == &ped);
    carSlot.mHandle = pedSlot.mHandle; // a counter set to the ped's handle, read as a car
    CHECK(static_cast<Car*>(carSlot) == nullptr && gMapErrors == 1);
    carSlot = &car;
    CHECK(static_cast<Car*>(carSlot) == &car);
    CHECK(carSlot.mHandle != pedSlot.mHandle);
    for (uint32_t forged : {0u, 3u, 0x12345678u, 0xFFFFFFFFu})
    {
        pedSlot.mHandle = forged;
        CHECK(static_cast<Ped*>(pedSlot) == nullptr);
    }
    CHECK(gMapErrors == 4); // all but the empty slot
    pedSlot = nullptr;
    CHECK(pedSlot.mHandle == 0);
}

bool ReadFile(const std::string& path, Bytes& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
    {
        return false;
    }
    out.clear();
    uint8_t buffer[65536];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0)
    {
        out.insert(out.end(), buffer, buffer + n);
    }
    fclose(f);
    return true;
}

std::string Lower(std::string s)
{
    for (char& c : s)
    {
        c = (char)tolower((unsigned char)c);
    }
    return s;
}

// The fronted's own style isn't a map's: it has no cars, objects or deltas
void TestGameData(const char* dir)
{
    DIR* d = opendir(dir);
    CHECK(d);
    int files = 0;
    while (const dirent* e = readdir(d))
    {
        const std::string name = e->d_name;
        const std::string ext = name.size() > 4 ? Lower(name.substr(name.size() - 4)) : "";
        std::string (*check)(const Bytes&) = ext == ".gmp" ? Gmp : ext == ".sty" ? Sty : ext == ".scr" ? Scr : nullptr;
        if (!check || Lower(name) == "fstyle.sty")
        {
            continue;
        }
        Bytes b;
        CHECK(ReadFile(std::string(dir) + "/" + name, b));
        const std::string error = check(b);
        if (!error.empty())
        {
            printf("FAIL %s: %s\n", name.c_str(), error.c_str());
            exit(1);
        }
        files++;
    }
    closedir(d);
    printf("%s: %d files pass\n", dir, files);
    CHECK(files > 0);
}
} // namespace

bool port_MapDataError(const char*)
{
    gMapErrors++;
    return false;
}

int main()
{
    TestGmp();
    TestSty();
    TestScr();
    TestFuzz();
    TestPtrSlot();
    if (const char* dir = getenv("GTA2_TEST_DATA"))
    {
        TestGameData(dir);
    }
    else
    {
        printf("GTA2_TEST_DATA unset: the game's files not checked\n");
    }
    printf("ok\n");
    return 0;
}
