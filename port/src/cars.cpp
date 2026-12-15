#include "cars.hpp"
#include "Car.hpp"
#include "Function.hpp"
#include "Game.hpp"
#include "Player.hpp"
#include "GameSession.hpp"
#include "Gang.hpp"
#include "Globals.hpp"
#include "ScriptManager.hpp"
#include "ScriptThread.hpp"
#include "TextTable.hpp"
#include "enums.hpp"
#include "gtx_0x106C.hpp"
#include "jobs.hpp"
#include "map_0x370.hpp"
#include "winmain.hpp"
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <utility>
#include <vector>

namespace PortCars
{
namespace
{
const s32 kModels = 256;
const s32 kBlocks = 256;
const s32 kNameSize = 40;

// Each district's file names (the .seq file's MAIN blocks) and what its files give, read once.
struct DistrictFiles
{
    char mSty[64];
    char mScr[64];
    bool mRead;
    u8 mWays[kModels];
};
DistrictFiles sDistricts[kMaxDistricts];
s32 sNumDistricts = -1;
s32 sDistrict = -1;

Car sCars[kModels];
wchar_t sNames[kModels][kNameSize];
s32 sNumCars;

// The district played: per block its zone's information (an index of the map's, -1 none) and the gang whose territory it
// is (-1 none), the gangs' cars, the parked cars.
s16 sInfoAt[kBlocks][kBlocks];
s8 sGangAt[kBlocks][kBlocks];
std::vector<Gang*> sGangs;
struct Parked
{
    s32 mModel;
    s32 mRemap; // -1: as made
    f32 mX, mY;
};
std::vector<Parked> sParked;

// Not cars to find: the hot dog van's dummies, the train's parts, the wrecks.
bool Listed(s32 model)
{
    using namespace car_model_enum;
    return model != HOTDOG_D1 && model != HOTDOG_D2 && model != HOTDOG_D3 && model != HOTDOG_D4 && model != TRAIN &&
        model != TRAINCAB && model != TRAINFB && !(model >= WRECK0 && model <= WRECK9);
}

bool SameName(const char* pA, const char* pB)
{
    for (; *pA && *pB; pA++, pB++)
    {
        const char a = *pA == '/' ? '\\' : (*pA >= 'A' && *pA <= 'Z' ? *pA + 32 : *pA);
        const char b = *pB == '/' ? '\\' : (*pB >= 'A' && *pB <= 'Z' ? *pB + 32 : *pB);
        if (a != b)
        {
            return false;
        }
    }
    return *pA == *pB;
}

// "Key = Value" of the .seq file's lines, as Frontend::GetMainAndBonusStagesFromSeqFile reads them.
void ReadSeq()
{
    sNumDistricts = 0;
    _finddata_t findInfo;
    find_handle_t hFind = _findfirst("data\\*.seq", &findInfo);
    if (hFind == -1)
    {
        return;
    }
    char path[300];
    snprintf(path, sizeof(path), "data\\%s", findInfo.name);
    _findclose(hFind);
    FILE* pFile = fopen(path, "rt");
    if (!pFile)
    {
        return;
    }
    char line[300];
    bool main = false;
    while (fgets(line, sizeof(line), pFile))
    {
        char key[64], value[200];
        if (sscanf(line, " %63[^= ] = %199s", key, value) != 2)
        {
            continue;
        }
        if (!strcmp(key, "MainOrBonus"))
        {
            main = !strcmp(value, "MAIN") && sNumDistricts < kMaxDistricts;
            if (main)
            {
                memset(&sDistricts[sNumDistricts++], 0, sizeof(DistrictFiles));
            }
        }
        else if (main && !strcmp(key, "STYFile"))
        {
            snprintf(sDistricts[sNumDistricts - 1].mSty, sizeof(sDistricts[0].mSty), "data\\%s", value);
        }
        else if (main && !strcmp(key, "SCRFile"))
        {
            snprintf(sDistricts[sNumDistricts - 1].mScr, sizeof(sDistricts[0].mScr), "data\\%s", value);
        }
    }
    fclose(pFile);
}

// A car's class in the traffic by its rating (DistributeCarsByRating), -1 if never.
s32 ClassOf(s32 rating)
{
    return rating == 99 || rating >= 30 ? -1 : rating / 10;
}

// Another district's files: its style's cars in the traffic (the CARI and RECY chunks), its script's parked cars and
// gangs' cars.
void ReadDistrict(DistrictFiles* pDistrict)
{
    pDistrict->mRead = true;
    if (FILE* pFile = fopen(pDistrict->mSty, "rb"))
    {
        std::vector<u8> cari, recy;
        bool hasRecy = false;
        u8 header[6];
        if (fread(header, 1, sizeof(header), pFile) == sizeof(header))
        {
            u8 chunk[8];
            while (fread(chunk, 1, sizeof(chunk), pFile) == sizeof(chunk))
            {
                u32 size;
                memcpy(&size, chunk + 4, sizeof(size));
                std::vector<u8>* pInto = !memcmp(chunk, "CARI", 4) ? &cari : (!memcmp(chunk, "RECY", 4) ? &recy : NULL);
                if (pInto && size < (1u << 20))
                {
                    pInto->resize(size);
                    if (size && fread(&(*pInto)[0], 1, size, pFile) != size)
                    {
                        break;
                    }
                    hasRecy = hasRecy || pInto == &recy;
                }
                else if (fseek(pFile, static_cast<long>(size), SEEK_CUR))
                {
                    break;
                }
            }
        }
        fclose(pFile);
        for (size_t p = 0; p + 15 <= cari.size();)
        {
            const u8 model = cari[p], rating = cari[p + 7], remaps = cari[p + 4];
            const size_t doorsAt = p + 14 + remaps;
            if (doorsAt >= cari.size())
            {
                break;
            }
            bool recycled = !hasRecy;
            for (size_t r = 0; r < recy.size() && recy[r] != 255 && !recycled; r++)
            {
                recycled = recy[r] == model;
            }
            if (recycled && ClassOf(rating) >= 0 && rating % 10)
            {
                pDistrict->mWays[model] |= kTraffic;
            }
            p = doorsAt + 1 + cari[doorsAt] * 2;
        }
    }
    // The script: u16 pointers[6000], u8 data[65536] (ScriptManager::Load).
    if (FILE* pFile = fopen(pDistrict->mScr, "rb"))
    {
        const size_t kPointers = GTA2_COUNTOF(((ScriptManager*)0)->mBasePointers);
        const size_t kData = sizeof(((ScriptManager*)0)->mScriptData);
        std::vector<u16> pointers(kPointers);
        std::vector<u8> data(kData);
        const bool ok = fread(&pointers[0], sizeof(u16), kPointers, pFile) == kPointers && fread(&data[0], 1, kData, pFile) == kData;
        fclose(pFile);
        for (size_t i = 1; ok && i < kPointers; i++)
        {
            const u32 at = pointers[i];
            if (!at || at + 0x1E > kData)
            {
                continue;
            }
            u16 type;
            s16 model;
            memcpy(&type, &data[at + 2], sizeof(type));
            memcpy(&model, &data[at + 0x1C], sizeof(model));
            const bool parked = type == SCRCMD_PARKED_CAR_DECSET_2D || type == SCRCMD_PARKED_CAR_DECSET_3D ||
                type == SCRCMD_PARKED_CAR_DECSET_2D_STR || type == SCRCMD_PARKED_CAR_DECSET_3D_STR;
            const bool gang = type == SCRCMD_SET_GANG_INFO1 || type == SCRCMD_SET_GANG_INFO2;
            if ((parked || gang) && model >= 0 && model < kModels)
            {
                pDistrict->mWays[model] |= parked ? kParked : kGangCar;
            }
        }
    }
}

// The district played's zones: each block's information as GetZoneInfoAt finds it (the first navigation zone with the
// block, its information; outside all, the first information), and the gangs' territories (GangPool: the gang zones of
// the gangs the respect meters show).
void ReadZones()
{
    for (s32 y = 0; y < kBlocks; y++)
    {
        for (s32 x = 0; x < kBlocks; x++)
        {
            // Outside every navigation zone the game takes the map's first information (car density 500, never set by
            // the scripts); in the three districts that is only the map's last row and column, off the land: left out.
            sInfoAt[y][x] = -1;
            sGangAt[y][x] = -1;
        }
    }
    sGangs.clear();
    if (!gMap_0x370 || !gMap_0x370->mpZones)
    {
        return;
    }
    const s32 count = gMap_0x370->mpZones->mNumZones;
    // Back from the last zone, so that the first with a block has it.
    for (s32 i = count - 1; i >= 0; i--)
    {
        const gmp_map_zone* pZone = gMap_0x370->GetZone(static_cast<u16>(i));
        if (!pZone)
        {
            continue;
        }
        const bool nav = pZone->mZoneType == Information_10 || pZone->mZoneType == Navigation_1 || pZone->mZoneType == Local_Navigation_15;
        s32 gang = -1;
        if (pZone->mZoneType == Gang_14 && gGangPool_CA8)
        {
            Gang* pGang = gGangPool_CA8->FindGangByName(pZone->mName);
            if (pGang && pGang->mUsed && pGang->HasKillRespectChange() && pGang->mArrowColour)
            {
                size_t g = 0;
                while (g < sGangs.size() && sGangs[g] != pGang)
                {
                    g++;
                }
                if (g == sGangs.size())
                {
                    sGangs.push_back(pGang);
                }
                gang = static_cast<s32>(g);
            }
        }
        if (!nav && gang < 0)
        {
            continue;
        }
        const s16 info = nav ? (gMap_0x370->mpZoneArray[i] ? static_cast<s16>(gMap_0x370->mpZoneArray[i]) : -1) : 0;
        for (s32 y = pZone->mY; y < pZone->mY + pZone->mH && y < kBlocks; y++)
        {
            for (s32 x = pZone->mX; x < pZone->mX + pZone->mW && x < kBlocks; x++)
            {
                if (nav)
                {
                    sInfoAt[y][x] = info;
                }
                else
                {
                    sGangAt[y][x] = static_cast<s8>(gang);
                }
            }
        }
    }
}

// The district played's script: its parked cars and its gangs' cars.
void ReadScript()
{
    sParked.clear();
    if (!gScriptManager)
    {
        return;
    }
    for (u32 i = 1; i < GTA2_COUNTOF(gScriptManager->mBasePointers); i++)
    {
        const SCR_CMD_HEADER* pCmd = gScriptManager->GetBasePointer(static_cast<u16>(i));
        if (!pCmd)
        {
            continue;
        }
        if (pCmd->mType == SCRCMD_PARKED_CAR_DECSET_2D || pCmd->mType == SCRCMD_PARKED_CAR_DECSET_3D ||
            pCmd->mType == SCRCMD_PARKED_CAR_DECSET_2D_STR || pCmd->mType == SCRCMD_PARKED_CAR_DECSET_3D_STR)
        {
            const SCR_CAR_DATA_DEC* pCar = static_cast<const SCR_CAR_DATA_DEC*>(pCmd);
            if (pCar->mCarId >= 0 && pCar->mCarId < kModels)
            {
                sParked.push_back(Parked{pCar->mCarId, pCar->mRemap, pCar->mPos.x.ToFloat(), pCar->mPos.y.ToFloat()});
            }
        }
    }
}

// The share of the traffic the car is where the player is (SelectTrafficCarModel), by the zone's information there and the
// gang whose territory it is.
f32 Share(const Car& car, s16 info, s8 gang)
{
    if (info < 0 || !gMap_0x370->mpZoneInfo)
    {
        return 0;
    }
    const gmp_zone_info& z = gMap_0x370->mpZoneInfo[info];
    if (!z.mCarDensity)
    {
        return 0;
    }
    f32 share = 0;
    if (car.mClass >= 0 && car.mClassSize > 0 && !(gCarManager_6C && gCarManager_6C->mSuppressedModel == car.mModel))
    {
        const s32 average = 1000 - z.mGoodcarRatio - z.mBadcarRatio - z.mPolicecarRatio - z.mGangcarRatio;
        const s32 ratio = car.mClass == 2 ? z.mGoodcarRatio : (car.mClass == 0 ? z.mBadcarRatio : (average > 0 ? average : 0));
        share += ratio / 1000.0f * car.mWeight / car.mClassSize;
    }
    if (car.mModel == car_model_enum::COPCAR)
    {
        share += z.mPolicecarRatio / 1000.0f;
    }
    if (gang >= 0 && static_cast<s32>(sGangs[gang]->mGangCarModel) == car.mModel)
    {
        share += z.mGangcarRatio / 1000.0f;
    }
    return share > 1.0f ? 1.0f : share;
}

f32 ShareAt(const Car& car, s32 x, s32 y)
{
    return Share(car, sInfoAt[y][x], sGangAt[y][x]);
}

// The information and gang pairs the blocks have, each once.
std::vector<std::pair<s16, s8>> sPairs;

void FindPairs()
{
    sPairs.clear();
    static bool seen[257][128];
    memset(seen, 0, sizeof(seen));
    for (s32 y = 0; y < kBlocks; y++)
    {
        for (s32 x = 0; x < kBlocks; x++)
        {
            const s16 info = sInfoAt[y][x];
            const s8 gang = sGangAt[y][x];
            if (info >= 0 && info < 256 && !seen[info][gang + 1])
            {
                seen[info][gang + 1] = true;
                sPairs.push_back(std::make_pair(info, gang));
            }
        }
    }
}

// The text's codes past 127 are glyphs (TextTable::RemapExtendedChar): back to the language's code page for the order of
// its alphabet (Windows-1251's Cyrillic from 0xC0 in order, Latin-1's accented letters).
u16 sAlphabet[256];

void ReadAlphabet()
{
    for (s32 g = 0; g < 256; g++)
    {
        sAlphabet[g] = static_cast<u16>(g);
    }
    for (s32 c = 255; c >= 128 && gText_0x14; c--)
    {
        const u16 g = gText_0x14->RemapExtendedChar(static_cast<u16>(c));
        if (g >= 128 && g < 256)
        {
            sAlphabet[g] = static_cast<u16>(c);
        }
    }
}

int CompareNames(const wchar_t* pA, const wchar_t* pB)
{
    for (;; pA++, pB++)
    {
        const u16 a = *pA < 256 ? sAlphabet[*pA] : *pA, b = *pB < 256 ? sAlphabet[*pB] : *pB;
        if (a != b || !a)
        {
            return a - b;
        }
    }
}

int CompareCars(const void* pA, const void* pB)
{
    const Car& a = *static_cast<const Car*>(pA);
    const Car& b = *static_cast<const Car*>(pB);
    if (a.mSpecial != b.mSpecial)
    {
        return a.mSpecial ? 1 : -1;
    }
    return CompareNames(sNames[a.mModel], sNames[b.mModel]);
}
} // namespace

bool Refresh()
{
    sNumCars = 0;
    if (!gGtx_0x106C || !gMap_0x370 || !gScriptManager || !gCarManager_6C || IsNetworkGame())
    {
        return false;
    }
    if (sNumDistricts < 0)
    {
        ReadSeq();
    }
    sDistrict = -1;
    for (s32 d = 0; d < sNumDistricts; d++)
    {
        if (SameName(sDistricts[d].mScr, gGameSession.GetScriptName()))
        {
            sDistrict = d;
        }
        else if (!sDistricts[d].mRead)
        {
            ReadDistrict(&sDistricts[d]);
        }
    }
    ReadZones();
    FindPairs();
    ReadScript();

    // The traffic's lists as DistributeCarsByRating makes them.
    s32 classSize[3] = {0, 0, 0};
    for (s32 m = 0; m < kModels; m++)
    {
        if (gGtx_0x106C->does_car_exist(static_cast<u8>(m)) && gGtx_0x106C->IsCarModelInRecycleList(static_cast<u8>(m)))
        {
            const car_info* pInfo = gGtx_0x106C->get_car_info_5AA3B0(static_cast<u8>(m));
            const s32 c = ClassOf(pInfo->rating);
            classSize[c >= 0 ? c : 0] += c >= 0 ? pInfo->rating % 10 : 0;
        }
    }
    for (s32 m = 0; m < kModels; m++)
    {
        if (!gGtx_0x106C->does_car_exist(static_cast<u8>(m)) || !Listed(m))
        {
            continue;
        }
        char key[16];
        snprintf(key, sizeof(key), "car%d", m);
        if (!gText_0x14 || !gText_0x14->KeyExists(key))
        {
            continue;
        }
        wcsncpy(sNames[m], gText_0x14->Find(key), kNameSize - 1);
        sNames[m][kNameSize - 1] = 0;
        gText_0x14->StrToUpper(sNames[m]);

        Car& car = sCars[sNumCars];
        car = Car{};
        car.mModel = m;
        car.mClass = -1;
        const car_info* pInfo = gGtx_0x106C->get_car_info_5AA3B0(static_cast<u8>(m));
        if (gGtx_0x106C->IsCarModelInRecycleList(static_cast<u8>(m)) && ClassOf(pInfo->rating) >= 0 && pInfo->rating % 10)
        {
            car.mClass = ClassOf(pInfo->rating);
            car.mWeight = pInfo->rating % 10;
            car.mClassSize = classSize[car.mClass];
            car.mHere |= kTraffic;
        }
        if (m == car_model_enum::COPCAR)
        {
            car.mHere |= kPolice;
        }
        for (Gang* pGang : sGangs)
        {
            if (static_cast<s32>(pGang->mGangCarModel) == m)
            {
                car.mHere |= kGangCar;
                car.mpGang = pGang;
            }
        }
        for (const Parked& parked : sParked)
        {
            car.mParked += parked.mModel == m;
        }
        car.mHere |= car.mParked ? kParked : 0;
        // Its colours: the gang's, the script's most used for it parked, else the traffic's first.
        for (s32 r = 0; r < pInfo->num_remaps && car.mNumColours < 15; r++)
        {
            car.mColours[car.mNumColours++] = pInfo->remap[r];
        }
        car.mColours[car.mNumColours++] = -1;
        car.mRemap = pInfo->num_remaps ? pInfo->remap[0] : -1;
        car.mGangIcon = -1;
        if (car.mpGang)
        {
            const u8 remap = static_cast<u8>(car.mpGang->mGangCarRemap);
            car.mRemap = remap == 0xFF ? -1 : remap;
            car.mGangIcon = car.mpGang->mArrowColour;
        }
        else if (car.mParked && !(car.mHere & kTraffic))
        {
            // The script's remap only takes on a car with remaps (Car::SetCarRemap, car_info::has_remaps); else it keeps
            // its own colours.
            car.mRemap = -1;
            s32 most = 0;
            for (const Parked& a : sParked)
            {
                s32 n = 0;
                for (const Parked& b : sParked)
                {
                    n += a.mModel == m && b.mModel == m && b.mRemap == a.mRemap;
                }
                if (n > most && pInfo->num_remaps > 1 && a.mRemap >= 0)
                {
                    most = n;
                    car.mRemap = a.mRemap;
                }
            }
        }
        sNumCars++;
    }
    // Where each is most of the traffic; the districts.
    for (s32 i = 0; i < sNumCars; i++)
    {
        Car& car = sCars[i];
        for (const auto& pair : sPairs)
        {
            const f32 share = Share(car, pair.first, pair.second);
            car.mBest = share > car.mBest ? share : car.mBest;
        }
        for (s32 d = 0; d < sNumDistricts; d++)
        {
            const u32 ways = d == sDistrict ? car.mHere : sDistricts[d].mWays[car.mModel];
            car.mDistricts |= ways ? 1u << d : 0;
        }
    }
    // The jobs that ask for each.
    static s32 sCarOf[kModels];
    for (s32 m = 0; m < kModels; m++)
    {
        sCarOf[m] = -1;
    }
    for (s32 i = 0; i < sNumCars; i++)
    {
        sCarOf[sCars[i].mModel] = i;
    }
    for (s32 j = 0; j < PortJobs::Count(); j++)
    {
        bool wanted[kModels];
        PortJobs::WantedModels(j, wanted);
        bool made[kModels];
        PortJobs::MadeModels(j, made);
        for (s32 m = 0; m < kModels; m++)
        {
            Car* pCar = wanted[m] && sCarOf[m] >= 0 ? &sCars[sCarOf[m]] : NULL;
            if (pCar && pCar->mNumJobs < static_cast<s32>(GTA2_COUNTOF(pCar->mJobs)))
            {
                pCar->mJobs[pCar->mNumJobs++] = j;
                pCar->mMadeByJob |= made[m];
            }
        }
    }
    // This district's: those found here, and those its jobs ask for that are not.
    s32 kept = 0;
    for (s32 i = 0; i < sNumCars; i++)
    {
        sCars[i].mSpecial = !sCars[i].mHere;
        if (sCars[i].mHere || sCars[i].mNumJobs)
        {
            sCars[kept++] = sCars[i];
        }
    }
    sNumCars = kept;
    ReadAlphabet();
    qsort(sCars, static_cast<size_t>(sNumCars), sizeof(Car), CompareCars);
    return sNumCars > 0;
}

s32 Count()
{
    return sNumCars;
}

const Car& Get(s32 car)
{
    return sCars[car];
}

bool Name(s32 car, wchar_t* pOut, s32 size)
{
    if (car < 0 || car >= sNumCars || size < 2)
    {
        return false;
    }
    wcsncpy(pOut, sNames[sCars[car].mModel], size - 1);
    pOut[size - 1] = 0;
    return pOut[0] != 0;
}

const wchar_t* ModelName(s32 model)
{
    return model >= 0 && model < kModels && sNames[model][0] ? sNames[model] : NULL;
}

s32 NumDistricts()
{
    return sNumDistricts > 0 ? sNumDistricts : 0;
}

s32 District()
{
    return sDistrict;
}

const wchar_t* DistrictName(s32 district)
{
    static const wchar_t* const kNames[kMaxDistricts] = {L"DOWNTOWN", L"RESIDENTIAL", L"INDUSTRIAL"};
    return district >= 0 && district < kMaxDistricts ? kNames[district] : L"";
}

s32 ParkedAt(s32 car, f32 (*pXy)[2], s32 max)
{
    s32 n = 0;
    for (const Parked& parked : sParked)
    {
        if (car >= 0 && car < sNumCars && parked.mModel == sCars[car].mModel && n < max)
        {
            pXy[n][0] = parked.mX;
            pXy[n][1] = parked.mY;
            n++;
        }
    }
    return n;
}

s32 Areas(s32 car, f32 (*pRects)[5], s32 max)
{
    if (car < 0 || car >= sNumCars || !(sCars[car].mHere & (kTraffic | kPolice | kGangCar)))
    {
        return 0;
    }
    // Each row's runs of one share, joined to the same run of the row above.
    struct Open
    {
        s32 mLeft, mRight, mTop;
        f32 mShare;
        bool mSeen;
    };
    std::vector<Open> open, next;
    s32 n = 0;
    const auto close = [&](const Open& o, s32 bottom) {
        if (n < max)
        {
            pRects[n][0] = static_cast<f32>(o.mLeft);
            pRects[n][1] = static_cast<f32>(o.mTop);
            pRects[n][2] = static_cast<f32>(o.mRight);
            pRects[n][3] = static_cast<f32>(bottom);
            pRects[n][4] = o.mShare;
            n++;
        }
    };
    for (s32 y = 0; y <= kBlocks; y++)
    {
        next.clear();
        for (Open& o : open)
        {
            o.mSeen = false;
        }
        for (s32 x = 0; y < kBlocks && x < kBlocks;)
        {
            const f32 share = ShareAt(sCars[car], x, y);
            s32 end = x + 1;
            while (end < kBlocks && ShareAt(sCars[car], end, y) == share)
            {
                end++;
            }
            if (share > 0)
            {
                bool joined = false;
                for (Open& o : open)
                {
                    if (!o.mSeen && o.mLeft == x && o.mRight == end && o.mShare == share)
                    {
                        o.mSeen = joined = true;
                        next.push_back(o);
                        break;
                    }
                }
                if (!joined)
                {
                    next.push_back(Open{x, end, y, share, true});
                }
            }
            x = end;
        }
        for (const Open& o : open)
        {
            if (!o.mSeen)
            {
                close(o, y);
            }
        }
        open.swap(next);
    }
    return n;
}

bool Target(s32 car, f32* pX, f32* pY)
{
    if (car < 0 || car >= sNumCars || !gGame_0x40 || !gGame_0x40->mLocalPlayer)
    {
        return false;
    }
    u8 px, py, pz;
    gGame_0x40->mLocalPlayer->GetPosU8(px, py, pz);
    const auto distance = [&](f32 x, f32 y) { return (x - px) * (x - px) + (y - py) * (y - py); };
    f32 best = -1;
    for (const Parked& parked : sParked)
    {
        if (parked.mModel == sCars[car].mModel && (best < 0 || distance(parked.mX, parked.mY) < best))
        {
            best = distance(parked.mX, parked.mY);
            *pX = parked.mX;
            *pY = parked.mY;
        }
    }
    if (best >= 0 || sCars[car].mBest <= 0)
    {
        return best >= 0;
    }
    for (s32 y = 0; y < kBlocks; y++)
    {
        for (s32 x = 0; x < kBlocks; x++)
        {
            const f32 cx = x + 0.5f, cy = y + 0.5f;
            if (ShareAt(sCars[car], x, y) >= sCars[car].mBest && (best < 0 || distance(cx, cy) < best))
            {
                best = distance(cx, cy);
                *pX = cx;
                *pY = cy;
            }
        }
    }
    return best >= 0;
}

bool Suppressed(s32 car)
{
    return car >= 0 && car < sNumCars && gCarManager_6C && gCarManager_6C->mSuppressedModel == sCars[car].mModel;
}

s32 Called(s32 car)
{
    if (car < 0 || car >= sNumCars)
    {
        return 0;
    }
    using namespace car_model_enum;
    switch (sCars[car].mModel)
    {
        case MEDICAR:
            return 1;
        case FIRETRUK:
            return 2;
        case SWATVAN:
            return 3;
        case EDSELFBI:
            return 4;
        case GUNJEEP:
        case apc:
        case TANK:
        case JEEP:
            return 5;
        default:
            return 0;
    }
}
} // namespace PortCars
