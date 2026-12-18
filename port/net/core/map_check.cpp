// port/net core (port/docs/netcode.md, "Map downloads"): see map_check.hpp. Each rule names what the game does with
// the value it bounds.
#include "map_check.hpp"
#include <ctype.h>
#include <set>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <vector>

namespace
{
uint16_t U16(const uint8_t* p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

uint32_t U32(const uint8_t* p)
{
    return (uint32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24);
}

std::string Fail(const char* format, ...)
{
    char text[200];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return text;
}

struct Chunk
{
    const uint8_t* data;
    uint32_t size;
};

// A chunked file (GBMP, GBST) as LoadMap and LoadSty read it: a 6-byte header, then chunks of a 4-character type and a
// 32-bit size, skipped when empty, until fewer than 8 bytes are left. <consumed> says how many bytes the loader reads
// for a chunk (its size, but for a reader that ignores it), or -1 and <error>.
template <typename Consumed>
std::string ReadChunks(const uint8_t* file, size_t size, const char* magic, std::vector<std::pair<std::string, Chunk>>& chunks,
                       Consumed consumed)
{
    if (!file || size < 6 || memcmp(file, magic, 4) != 0)
    {
        return Fail("not a %.4s file", magic);
    }
    size_t at = 6;
    while (size - at >= 8)
    {
        const std::string type((const char*)file + at, 4);
        const uint32_t n = U32(file + at + 4);
        at += 8;
        if (n == 0)
        {
            continue;
        }
        std::string error;
        const int64_t used = consumed(type, file + at, size - at, n, error);
        if (used < 0)
        {
            return error;
        }
        if ((uint64_t)used > size - at)
        {
            return Fail("chunk %s past the end of the file", type.c_str());
        }
        for (const auto& c : chunks)
        {
            if (c.first == type)
            {
                return Fail("two %s chunks", type.c_str());
            }
        }
        chunks.push_back({type, {file + at, (uint32_t)used}});
        at += (size_t)used;
    }
    if (at != size)
    {
        return "bytes after the last chunk";
    }
    return "";
}

const Chunk* Find(const std::vector<std::pair<std::string, Chunk>>& chunks, const char* type)
{
    for (const auto& c : chunks)
    {
        if (c.first == type)
        {
            return &c.second;
        }
    }
    return nullptr;
}

// gmp_compressed_map_32 and Map_0x370::load_dmap
const uint32_t kBaseBytes = 256 * 256 * 4;
const uint32_t kMaxWords = 0x20000;
const uint32_t kSpareColumnWords = 1024;
const uint32_t kSpareBlocks = 200;
const uint32_t kBlockBytes = 12;
const int kMaxLevels = 8; // the map's z 0..7: the renderer, lights, sprite layers
// RouteFinder::Load_RGEN: Junction[545], two JunctionSegment[545] and three u16, whatever the chunk's size
const uint32_t kJunctions = 545;
const uint32_t kRgenBytes = kJunctions * 16 + 2 * kJunctions * 8 + 6;

std::string CheckDmap(const Chunk& c)
{
    if (c.size < kBaseBytes + 8)
    {
        return "DMAP too short";
    }
    const uint32_t columnWords = U32(c.data + kBaseBytes);
    if (columnWords > kMaxWords - kSpareColumnWords || c.size < kBaseBytes + 8 + 4 * columnWords)
    {
        return "DMAP column count";
    }
    const uint8_t* columns = c.data + kBaseBytes + 4;
    const uint32_t blocks = U32(columns + 4 * columnWords);
    if (blocks > kMaxWords - kSpareBlocks || c.size != kBaseBytes + 8 + 4 * columnWords + kBlockBytes * blocks)
    {
        return "DMAP block count";
    }
    const uint8_t* block = columns + 4 * columnWords + 4;
    std::vector<uint8_t> checked(columnWords, 0);
    for (uint32_t i = 0; i < 256 * 256; i++)
    {
        const uint32_t col = U32(c.data + 4 * i);
        if (col >= columnWords)
        {
            return Fail("DMAP column %u out of the column data", col);
        }
        if (checked[col])
        {
            continue;
        }
        checked[col] = 1;
        const int height = columns[4 * col];
        const int offset = columns[4 * col + 1];
        if (offset > height || height > kMaxLevels)
        {
            return Fail("DMAP column %u: offset %d, height %d", col, offset, height);
        }
        // Map_0x370::CheckColumnHasSolidAbove reads the first block of any column
        const uint32_t n = height - offset > 0 ? height - offset : 1;
        if (n > columnWords - col - 1)
        {
            return Fail("DMAP column %u past the column data", col);
        }
        for (uint32_t z = 0; z < n; z++)
        {
            const uint32_t b = U32(columns + 4 * (col + 1 + z));
            if (b >= blocks)
            {
                return Fail("DMAP column %u: block %u of %u", col, b, blocks);
            }
            // A slope 63 block is a railway's: the walkers dereference the block above it (GetRoadBlockAt)
            if ((int)z < height - offset && (block[kBlockBytes * b + 11] & 0xFC) == 0xFC && offset + (int)z + 1 >= height)
            {
                return Fail("DMAP column %u: slope 63 block without a block above", col);
            }
        }
    }
    return "";
}

struct Zone
{
    uint8_t type;
    const uint8_t* name;
    uint8_t length;
};

bool SameBytes(const Zone& a, const Zone& b, int n)
{
    return a.length >= n && b.length >= n && memcmp(a.name, b.name, n) == 0;
}

std::string CheckZones(const Chunk& c)
{
    std::vector<Zone> zones;
    for (uint32_t at = 0; at < c.size;)
    {
        if (c.size - at < 6 || c.size - at - 6 < c.data[at + 5])
        {
            return "ZONE records past the chunk"; // Map_0x370::build_zone_list walks them to its end
        }
        zones.push_back({c.data[at], c.data + at + 6, c.data[at + 5]});
        at += 6 + c.data[at + 5];
    }
    if (zones.size() > 0xFFFF)
    {
        return "too many zones";
    }
    int trafficLights = 0;
    int stations = 0;
    std::vector<std::string> gangs;
    for (const Zone& z : zones)
    {
        trafficLights += z.type == 2;
        stations += z.type == 6 || z.type == 7;
        if (z.type == 14)
        {
            // GangPool::AddGangForMapZone: names alike in their first 4 letters (_strnicmp) are one gang
            if (z.length < 4)
            {
                return "gang zone name shorter than 4";
            }
            std::string key;
            for (int i = 0; i < 4 && z.name[i]; i++)
            {
                key += (char)tolower(z.name[i]);
            }
            bool known = false;
            for (const std::string& g : gangs)
            {
                known |= g == key;
            }
            if (!known)
            {
                gangs.push_back(key);
            }
        }
        // PublicTransport compares 5 and 6 bytes of these names
        if (z.type == 6 || z.type == 11 || z.type == 12 || z.type == 13)
        {
            if (z.length < 6)
            {
                return "railway zone name shorter than 6";
            }
        }
    }
    if (trafficLights > 100)
    {
        return "more than 100 traffic light zones"; // TrafficLights::mTrafficLights[100]
    }
    if (stations > 100)
    {
        return "more than 100 platform and bus stop zones"; // PublicTransport::mStations[100]
    }
    if (gangs.size() > 10)
    {
        return "more than 10 gangs"; // GangPool::mGangList[10]
    }
    // PublicTransport::InitTrainStations: the platforms of track trakN, at most 5, numbered by their 6th letter from 0,
    // each with the entry, exit and stop zones of its first 6 letters (FindStationZoneByName)
    for (char track = '0'; track <= '4'; track++)
    {
        const char name[6] = {'t', 'r', 'a', 'k', track, 0};
        std::set<uint8_t> numbers;
        int platforms = 0;
        for (const Zone& p : zones)
        {
            if (p.type != 6 || memcmp(p.name, name, 5) != 0)
            {
                continue;
            }
            platforms++;
            numbers.insert(p.name[5]);
            for (uint8_t type = 11; type <= 13; type++)
            {
                bool found = false;
                for (const Zone& z : zones)
                {
                    found |= z.type == type && SameBytes(z, p, 6);
                }
                if (!found)
                {
                    return Fail("platform %.6s without its zone of type %d", (const char*)p.name, type);
                }
            }
        }
        if (platforms > 5 || (int)numbers.size() != platforms || (platforms && *numbers.rbegin() != '0' + platforms - 1) ||
            (platforms && *numbers.begin() != '0'))
        {
            return Fail("track %s: platforms not numbered 0 to at most 4", name);
        }
    }
    return "";
}

std::string CheckAnims(const Chunk& c)
{
    for (uint32_t at = 0; at < c.size;)
    {
        // Map_0x370::AddTileAnimations walks the records until it reaches the chunk's end exactly
        if (c.size - at < 6 || (c.size - at - 6) / 2 < c.data[at + 4])
        {
            return "ANIM records past the chunk";
        }
        const uint16_t base = U16(c.data + at);
        const uint8_t length = c.data[at + 4];
        if (base >= 1024 || length == 0) // tile_array::mTileMapping[1024]; TileAnim counts frames to length - 1
        {
            return Fail("animation of tile %u, %u frames", base, length);
        }
        for (int i = 0; i < length; i++)
        {
            if (U16(c.data + at + 6 + 2 * i) >= 992) // a style's tiles; 992..1023 are the remapped ones
            {
                return Fail("animation of tile %u: frame tile %u", base, U16(c.data + at + 6 + 2 * i));
            }
        }
        at += 6 + 2 * length;
    }
    return "";
}

std::string CheckRgen(const Chunk& c)
{
    const uint8_t* junctions = c.data;
    for (uint32_t j = 0; j < kJunctions; j++)
    {
        // RouteFinder::FindArrowBlockInJunction loops a u8 up to these
        if (junctions[16 * j + 14] == 255 || junctions[16 * j + 15] == 255)
        {
            return Fail("RGEN junction %u reaches 255", j);
        }
    }
    const uint8_t* counts = c.data + kRgenBytes - 4;
    for (int s = 0; s < 2; s++)
    {
        const uint16_t n = U16(counts + 2 * s);
        if (n > kJunctions)
        {
            return "RGEN segment count";
        }
        const uint8_t* segments = c.data + kJunctions * 16 + s * kJunctions * 8;
        for (uint16_t i = 0; i < n; i++)
        {
            if (U16(segments + 8 * i) >= kJunctions || U16(segments + 8 * i + 2) >= kJunctions)
            {
                return "RGEN segment junction";
            }
        }
    }
    return "";
}

// PALB, SPRB and FONB counts of the 1999 styles: the game's code indexes sprites, remaps and glyphs with constants
// up to these, so a style has at least as many
const uint16_t kMinSprites[6] = {77, 474, 552, 90, 173, 723}; // car, ped, code_obj, map_obj, user, font
const uint16_t kMinRemaps[6] = {37, 53, 6, 1, 15, 9}; // car, ped, code_obj, map_obj, user, font
const uint16_t kMinGlyphs[7] = {144, 144, 144, 1, 1, 145, 144};
const uint32_t kPage = 256 * 256;

struct Sprite
{
    uint32_t offset;
    uint8_t w, h;
};

// sprite_delta::ApplyToPixels or ApplyMirroredToPixels on a 256-wide page, every byte inside the sprite's w x h
bool DeltaInside(const uint8_t* p, uint32_t len, const Sprite& s, bool mirrored)
{
    int64_t at = mirrored ? s.w - 1 : 0;
    for (uint32_t i = 0; i < len;)
    {
        const uint32_t skip = U16(p + i);
        const uint32_t n = p[i + 2];
        if (mirrored)
        {
            const uint32_t col2 = (skip & 0xFF) << 1;
            at += (int64_t)skip - col2 + (col2 >= 0x100 ? 0x200 : 0);
        }
        else
        {
            at += skip;
        }
        for (uint32_t k = 0; k < n; k++)
        {
            if (at < 0 || (at & 0xFF) >= s.w || (at >> 8) >= s.h)
            {
                return false;
            }
            at += mirrored ? -1 : 1;
        }
        i += 3 + n;
    }
    return true;
}

std::string CheckDeltas(const Chunk& index, const Chunk& store, const std::vector<Sprite>& sprites)
{
    std::set<uint16_t> seen;
    uint64_t total = 0;
    for (uint32_t at = 0; at < index.size;)
    {
        // gtx_0x106C::load_delx walks the entries until the chunk's end
        if (index.size - at < 4 || (index.size - at - 4) / 2 < index.data[at + 2])
        {
            return "DELX entries past the chunk";
        }
        const uint16_t which = U16(index.data + at);
        const uint8_t count = index.data[at + 2];
        if (which >= sprites.size() || !seen.insert(which).second)
        {
            return Fail("deltas of sprite %u", which);
        }
        for (int d = 0; d < count; d++)
        {
            const uint16_t len = U16(index.data + at + 4 + 2 * d);
            if (len > store.size - total)
            {
                return "DELX past DELS";
            }
            const uint8_t* p = store.data + total;
            for (uint32_t i = 0; i < len;)
            {
                // Runs of a 16-bit skip, a length (the mirrored copy loops 2^32 times on 0) and that many bytes
                if (len - i < 3 || p[i + 2] == 0 || len - i - 3 < p[i + 2])
                {
                    return Fail("delta %d of sprite %u: runs", d, which);
                }
                i += 3 + p[i + 2];
            }
            if (!DeltaInside(p, len, sprites[which], false) || !DeltaInside(p, len, sprites[which], true))
            {
                return Fail("delta %d of sprite %u outside the sprite", d, which);
            }
            total += len;
        }
        at += 4 + 2 * count;
    }
    return "";
}

std::string CheckCars(const Chunk& c, uint16_t carSprites, uint16_t carRemaps)
{
    std::set<uint8_t> models;
    int sprites = 0;
    for (uint32_t at = 0; at < c.size;)
    {
        // gtx_0x106C::BuildCarInfoContainer: car_info of 15 bytes, the remaps, the doors' count and the doors
        if (c.size - at < 15 || c.size - at - 15 < c.data[at + 4] ||
            (c.size - at - 15 - c.data[at + 4]) / 2 < c.data[at + 14 + c.data[at + 4]])
        {
            return "CARI entries past the chunk";
        }
        const uint8_t* car = c.data + at;
        const uint8_t model = car[0];
        const uint8_t remaps = car[4];
        const uint8_t doors = car[14 + remaps];
        // CarInfoTable's models from the game's nyc.gci are 0..86
        if (model > 86 || !models.insert(model).second)
        {
            return Fail("car model %u", model);
        }
        if (car[1] > 1 || car[2] > 128 || car[3] > 128 || remaps > 64)
        {
            return Fail("car model %u: sprite, size or remaps", model);
        }
        sprites += car[1];
        for (int r = 0; r < remaps; r++)
        {
            if (car[14 + r] >= carRemaps)
            {
                return Fail("car model %u: remap %u", model, car[14 + r]);
            }
        }
        if (doors > 4) // Car::mDoors[4]
        {
            return Fail("car model %u: %u doors", model, doors);
        }
        at += 15 + remaps + 2 * doors;
    }
    if (models.size() > 255) // car_info_container::mCount is a u8
    {
        return "more than 255 car models";
    }
    if (sprites > carSprites || sprites > 256) // the u8 running sprite index of BuildCarInfoContainer
    {
        return "more car sprites than the style's";
    }
    return "";
}

// gtx_0x106C::load_spec: 9 lists of tile numbers, each up to a 0, read whatever the chunk's size
int64_t SpecBytes(const uint8_t* data, size_t left, std::string& error)
{
    size_t at = 0;
    for (int list = 0; list < 9; list++)
    {
        for (;;)
        {
            if (left - at < 2)
            {
                error = "SPEC past the end of the file";
                return -1;
            }
            const uint16_t tile = U16(data + at);
            at += 2;
            if (!tile)
            {
                break;
            }
            if (tile >= 1024) // gtx_0x106C::mSpec[1024]
            {
                error = Fail("SPEC tile %u", tile);
                return -1;
            }
        }
    }
    return (int64_t)at;
}

// ScriptManager: u16 mBasePointers[6000], u8 mScriptData[65536], a u16 string table size, then the strings
const size_t kPointers = 6000;
const size_t kData = 65536;
const size_t kStringsAt = kPointers * 2 + kData + 2;
const size_t kStringBytes = 5118; // what Load reads of them
// Room for the largest command a pointer can lead to (SCR_CRANE_BASIC_DEC's 0x30 bytes), and a margin
const size_t kCommandRoom = 0x100;
const int kMissions = 31; // ScriptManager::mMissionBasePtrIdx[31] and the mission data arrays
const size_t kMissionName = 64; // LoadSubScripts' path in gTmpBuffer[256]
// SCRCMD_COUNTER_SAVE and SCRCMD_COUNTER_SET_SAVE, which SaveScriptCounters copies to the save's 300
const uint16_t kCounterSave = 275;
const uint16_t kCounterSetSave = 276;
const int kSavedCounters = 300;
} // namespace

std::string net::CheckGmp(const uint8_t* data, size_t size)
{
    std::vector<std::pair<std::string, Chunk>> chunks;
    std::string error = ReadChunks(data, size, "GBMP", chunks,
                                   [](const std::string& type, const uint8_t*, size_t, uint32_t n, std::string& e) -> int64_t {
                                       if (type == "RGEN" && n != kRgenBytes)
                                       {
                                           e = "RGEN size";
                                           return -1;
                                       }
                                       return n;
                                   });
    if (!error.empty())
    {
        return error;
    }
    const Chunk* dmap = Find(chunks, "DMAP");
    const Chunk* zone = Find(chunks, "ZONE");
    if (!dmap || !zone) // LoadMap: a map without DMAP is fatal; do_process_loaded_zone_data reads the ZONE list
    {
        return "no DMAP or ZONE chunk";
    }
    if (!(error = CheckDmap(*dmap)).empty() || !(error = CheckZones(*zone)).empty())
    {
        return error;
    }
    if (const Chunk* c = Find(chunks, "ANIM"))
    {
        if (!(error = CheckAnims(*c)).empty())
        {
            return error;
        }
    }
    if (const Chunk* c = Find(chunks, "RGEN"))
    {
        if (!(error = CheckRgen(*c)).empty())
        {
            return error;
        }
    }
    if (const Chunk* c = Find(chunks, "MOBJ"))
    {
        if (c->size % 6) // Map_0x370::load_mobj's FatalError otherwise
        {
            return "MOBJ size";
        }
    }
    if (const Chunk* c = Find(chunks, "LGHT"))
    {
        // LightPool holds 3000, with the traffic lights' and the script's
        if (c->size % 16 || c->size / 16 > 2500)
        {
            return "LGHT size";
        }
    }
    return "";
}

std::string net::CheckSty(const uint8_t* data, size_t size)
{
    std::vector<std::pair<std::string, Chunk>> chunks;
    std::string error = ReadChunks(data, size, "GBST", chunks,
                                   [](const std::string& type, const uint8_t* p, size_t left, uint32_t n, std::string& e) -> int64_t {
                                       if (type == "SPEC")
                                       {
                                           const int64_t used = SpecBytes(p, left, e);
                                           if (used >= 0 && used != n)
                                           {
                                               e = "SPEC size";
                                               return -1;
                                           }
                                           return used;
                                       }
                                       return n;
                                   });
    if (!error.empty())
    {
        return error;
    }
    if (U16(data + 4) != 700)
    {
        return "style version";
    }
    // All of them: SetDataPtrs, the texture cache and the game read each without a null test
    const char* required[] = {"PALB", "SPRB", "FONB", "SPRX", "SPRG", "PALX", "PPAL", "TILE", "DELX", "DELS", "CARI", "OBJI"};
    for (const char* type : required)
    {
        if (!Find(chunks, type))
        {
            return Fail("no %s chunk", type);
        }
    }
    const Chunk& palb = *Find(chunks, "PALB");
    const Chunk& sprb = *Find(chunks, "SPRB");
    const Chunk& fonb = *Find(chunks, "FONB");
    const Chunk& sprx = *Find(chunks, "SPRX");
    const Chunk& sprg = *Find(chunks, "SPRG");
    const Chunk& palx = *Find(chunks, "PALX");
    const Chunk& ppal = *Find(chunks, "PPAL");
    const Chunk& tile = *Find(chunks, "TILE");

    // Palettes: PALB's 8 counts index PALX's 16384 virtual palettes, which name physical ones in PPAL's 64-palette pages
    if (palb.size != 16 || palx.size != 32768 || ppal.size % kPage)
    {
        return "PALB, PALX or PPAL size";
    }
    uint32_t palettes = 0;
    for (int i = 0; i < 8; i++)
    {
        palettes += U16(palb.data + 2 * i);
    }
    if (palettes > 16384)
    {
        return "PALB counts past PALX";
    }
    for (int i = 0; i < 6; i++)
    {
        if (U16(palb.data + 4 + 2 * i) < kMinRemaps[i])
        {
            return Fail("PALB remap count %d", i);
        }
    }
    const uint32_t physical = ppal.size / kPage * 64;
    for (uint32_t i = 0; i < 16384; i++)
    {
        if (U16(palx.data + 2 * i) >= physical) // gtx_0x106C::GetPalData
        {
            return Fail("PALX %u: palette %u of %u", i, U16(palx.data + 2 * i), physical);
        }
    }

    // Tiles: 16 to a 256x256 page; the game's tile numbers reach 991 (992..1023 map to others, tile_array)
    if (tile.size % kPage || tile.size / 4096 < 992 || tile.size / 4096 > 1024)
    {
        return "TILE size";
    }

    // Sprites: SPRB's 6 counts index SPRX, whose entries are rectangles in SPRG's 256x256 pages
    if (sprb.size != 12 || sprx.size % 8 || sprx.size / 8 > 65534 || sprg.size % kPage || !sprg.size)
    {
        return "SPRB, SPRX or SPRG size";
    }
    std::vector<Sprite> sprites(sprx.size / 8);
    for (size_t i = 0; i < sprites.size(); i++)
    {
        Sprite& s = sprites[i];
        s = {U32(sprx.data + 8 * i), sprx.data[8 * i + 4], sprx.data[8 * i + 5]};
        if (!s.w || !s.h || (s.offset & 0xFF) + s.w > 256 || ((s.offset >> 8) & 0xFF) + s.h > 256 ||
            s.offset / kPage >= sprg.size / kPage)
        {
            return Fail("sprite %u outside its page", (unsigned)i);
        }
    }
    uint32_t sum = 0;
    for (int i = 0; i < 6; i++)
    {
        const uint16_t n = U16(sprb.data + 2 * i);
        if (n < kMinSprites[i])
        {
            return Fail("SPRB count %d", i);
        }
        if ((uint32_t)n * U16(palb.data + 4 + 2 * i) > 0xFFFF) // TextureCache's u16 texture counts
        {
            return Fail("SPRB count %d times its remaps", i);
        }
        sum += n;
    }
    // TextureCache::LoadTextures makes a texture of each of PALB's sprite palettes' sprites
    if (sum > sprites.size() || U16(palb.data + 2) < sum || U16(palb.data + 2) > sprites.size())
    {
        return "SPRB counts past SPRX";
    }
    const uint16_t carSprites = U16(sprb.data);
    for (uint16_t i = 0; i < carSprites; i++)
    {
        if (sprites[i].w > 64 || sprites[i].h > 128) // SpriteMaskCache's 64x64 and 64x128 damage masks
        {
            return Fail("car sprite %u larger than 64x128", i);
        }
    }

    // Fonts: the 7 of InitFontTypes, glyphs counted in SPRB's font sprites
    if (fonb.size != 16 || U16(fonb.data) != 7)
    {
        return "FONB: not 7 fonts";
    }
    uint32_t glyphs = 0;
    for (int f = 0; f < 7; f++)
    {
        const uint32_t at = sum - U16(sprb.data + 10) + glyphs;
        if (U16(fonb.data + 2 + 2 * f) < kMinGlyphs[f] || at >= sum)
        {
            return Fail("font %d glyphs", f);
        }
        // KanjiFont draws 16x17 and 32x34 glyphs into the first sprite of fonts 3 and 4
        const Sprite& first = sprites[at];
        if ((f == 3 && (first.w < 16 || first.h < 17)) || (f == 4 && (first.w < 32 || first.h < 34)))
        {
            return Fail("font %d glyph size", f);
        }
        glyphs += U16(fonb.data + 2 + 2 * f);
    }
    if (glyphs != U16(sprb.data + 10))
    {
        return "FONB glyphs not SPRB's font sprites";
    }

    if (!(error = CheckDeltas(*Find(chunks, "DELX"), *Find(chunks, "DELS"), sprites)).empty() ||
        !(error = CheckCars(*Find(chunks, "CARI"), carSprites, U16(palb.data + 4))).empty())
    {
        return error;
    }

    // Map objects: ObjectDefinitions holds 300 definitions, 126 of the code's templates and up to 63 clones among them
    const Chunk& obji = *Find(chunks, "OBJI");
    uint32_t objectSprites = 0;
    for (uint32_t i = 0; i + 1 < obji.size; i += 2)
    {
        objectSprites += obji.data[i + 1];
    }
    if (obji.size % 2 || obji.size / 2 > 100 || objectSprites > U16(sprb.data + 6))
    {
        return "OBJI";
    }

    // gtx_0x106C::IsCarModelInRecycleList scans up to a byte of 255
    if (const Chunk* recy = Find(chunks, "RECY"))
    {
        if (!memchr(recy->data, 0xFF, recy->size))
        {
            return "RECY without its end";
        }
    }
    return "";
}

std::string net::CheckScr(const uint8_t* data, size_t size)
{
    if (!data || size < kStringsAt || size - kStringsAt > kStringBytes)
    {
        return "script size";
    }
    int savedCounters = 0;
    for (size_t i = 0; i < kPointers; i++)
    {
        const uint16_t at = U16(data + 2 * i);
        if (at > kData - kCommandRoom)
        {
            return Fail("command %u at the end of the data", (unsigned)i);
        }
        const uint16_t type = U16(data + kPointers * 2 + at + 2);
        savedCounters += at && (type == kCounterSave || type == kCounterSetSave);
    }
    if (savedCounters > kSavedCounters)
    {
        return "too many saved counters";
    }
    // ScriptManager::LoadStringTbl walks the strings up to the table's size, each a 9-byte str_table_entry and a name
    // whose strlen it takes; LoadSubScripts makes a file name of a mission's (type 21)
    const uint16_t tableSize = U16(data + kStringsAt - 2);
    const uint8_t* strings = data + kStringsAt;
    if (tableSize > size - kStringsAt)
    {
        return "string table size";
    }
    int missions = 0;
    for (size_t at = 0; at < tableSize;)
    {
        if (tableSize - at < 9 || tableSize - at - 9 < strings[at + 8])
        {
            return "strings past the table";
        }
        const uint8_t* name = strings + at + 9;
        const uint8_t length = strings[at + 8];
        const uint8_t* end = (const uint8_t*)memchr(name, 0, length);
        if (!end)
        {
            return "string without its end";
        }
        if (U16(strings + at + 4) == 21)
        {
            // Its last 3 letters become "SCR", the name a file's in the map's folder
            const size_t n = end - name;
            if (++missions > kMissions || n < 3 || n > kMissionName || name[0] == '.')
            {
                return "mission name";
            }
            for (size_t i = 0; i < n; i++)
            {
                if (!isalnum(name[i]) && name[i] != '_' && name[i] != '-' && name[i] != '.')
                {
                    return "mission name";
                }
            }
        }
        at += 9 + length;
    }
    return "";
}
