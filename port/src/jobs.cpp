#include "jobs.hpp"
#include "Game.hpp"
#include "Gang.hpp"
#include "Globals.hpp"
#include "Object_5C.hpp"
#include "Ped.hpp"
#include "Player.hpp"
#include "ScriptManager.hpp"
#include "ScriptThread.hpp"
#include "TextTable.hpp"
#include "sprite.hpp"
#include "winmain.hpp"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

namespace PortJobs
{
namespace
{
// A district has 21 jobs from 15 phones; a script of another's may have more.
const s32 kMaxPhones = 31;
const s32 kMaxJobs = 48;
const s32 kMaxGangs = 3;
const s32 kDeadPhone = 174; // objects::dead_phone_174, the model of a phone whose jobs are done

struct Phone
{
    const SCR_PHONE_TEMPLATE* mpCmd;
    u16 mObj; // the phone's pointer in the script
    bool mEasy; // DO_EASY_PHONE: one job, no second
};

Phone sPhones[kMaxPhones];
s32 sNumPhones;
Job sJobs[kMaxJobs];
s32 sJobPhones[kMaxJobs][2]; // the phones that give it, -1 if fewer
s32 sNumJobs;
Gang* sGangs[kMaxGangs];
s32 sNumGangs;

s32 Counter(u16 idx)
{
    const SCR_POINTER* pPointer = idx ? static_cast<const SCR_POINTER*>(gScriptManager->GetBasePointer(idx)) : NULL;
    return pPointer ? pPointer->mCounter : 0;
}

Object* PhoneObject(const Phone& phone)
{
    SCR_POINTER* pPointer = static_cast<SCR_POINTER*>(gScriptManager->GetBasePointer(phone.mObj));
    return pPointer ? static_cast<Object*>(pPointer->mObj) : NULL;
}

bool Dead(const Phone& phone)
{
    const Object* pObj = PhoneObject(phone);
    return !pObj || pObj->mModel == kDeadPhone;
}

// The phone's colour as its arrow has it (Hud_Arrow_7C_Array::place_gang_phone): by the respect wanted, as a dead phone
// has no colour left.
s32 Colour(const Phone& phone)
{
    return phone.mEasy || phone.mpCmd->mRespect == 0 ? 3 : (phone.mpCmd->mRespect < 4 ? 1 : 2);
}

Gang* PhoneGang(const Phone& phone)
{
    str_table_entry* pName = gScriptManager->FindStringById(phone.mpCmd->mGangname);
    return pName && gGangPool_CA8 ? gGangPool_CA8->FindGangByName(pName->get_name()) : NULL;
}

// The lowest respect the phone gives its jobs at (ScriptThread::Handle_PHONE_TEMPLATE: respect / 20 at least that, the
// division towards 0).
s32 MinRespect(const Phone& phone)
{
    const s32 wanted = phone.mpCmd->mRespect;
    return wanted > 0 ? wanted * 20 : (wanted == 0 ? -19 : wanted * 20 - 19);
}

// The commands of a job's preloaded script (ScriptManager::LoadSubScripts) in the order of its pointers: f gets each
// command's bytes and how many the script has from there; stops when f returns true. False if the script is not loaded.
template <typename F>
bool ForMissionBytes(u16 mission, F f)
{
    str_table_entry* pName = gScriptManager->FindStringById(mission);
    if (!pName || !gScriptManager->mbPreloadMissionScripts)
    {
        return false;
    }
    const s32 idx = pName->mZoneIdx;
    if (idx < 0 || idx >= static_cast<s32>(GTA2_COUNTOF(gScriptManager->mMissionStartCmd)))
    {
        return false;
    }
    const u16* pPointers = reinterpret_cast<const u16*>(&gScriptManager->mMissionBasePointers[3072 * idx]);
    const u8* pData = &gScriptManager->mMissionScriptData[20000 * idx];
    const u32 length = static_cast<u32>(gScriptManager->mMissionScriptDataLen[idx]);
    const u32 end = length < 20000 ? length : 20000;
    const u32 first = pPointers[0];
    for (s32 i = 0; i < 1536 && first; i++)
    {
        const u32 at = pPointers[i];
        if (at < first || at - first + sizeof(SCR_TWO_PARAMS) > end)
        {
            continue;
        }
        if (f(pData + (at - first), end - (at - first)))
        {
            break;
        }
    }
    return true;
}

// Each command copied as two parameters (enough for its type and first two).
template <typename F>
bool ForMissionCommands(u16 mission, F f)
{
    return ForMissionBytes(mission, [&](const u8* pCmd, u32) {
        SCR_TWO_PARAMS cmd;
        memcpy(&cmd, pCmd, sizeof(cmd));
        return f(cmd);
    });
}

// The job's title: the first DISPLAY_MESSAGE of type 0 in its script, as RETRY takes it from the script loaded
// (PortRetry::JobLoaded).
u16 FindTitle(u16 mission)
{
    u16 title = 0;
    ForMissionCommands(mission, [&](const SCR_TWO_PARAMS& cmd) {
        if (cmd.mType == SCRCMD_DISPLAY_MESSAGE && cmd.mUnsigned2 == 0)
        {
            title = cmd.mUnsigned1;
            return true;
        }
        return false;
    });
    return title;
}

s32 AddJob(u16 mission, s32 phone)
{
    for (s32 i = 0; i < sNumJobs; i++)
    {
        if (sJobs[i].mMission == mission)
        {
            if (sJobPhones[i][1] < 0 && sJobPhones[i][0] != phone)
            {
                sJobPhones[i][1] = phone;
            }
            return i;
        }
    }
    if (sNumJobs == kMaxJobs)
    {
        return kNoJob;
    }
    Job& job = sJobs[sNumJobs];
    job = Job{};
    job.mMission = mission;
    job.mTitle = FindTitle(mission);
    job.mpGang = PhoneGang(sPhones[phone]);
    job.mColour = Colour(sPhones[phone]);
    job.mAfter[0] = job.mAfter[1] = kNoJob;
    job.mRespect = MinRespect(sPhones[phone]);
    sJobPhones[sNumJobs][0] = phone;
    sJobPhones[sNumJobs][1] = -1;
    return sNumJobs++;
}

// The phones, from their threads (THREAD_DECLARE4 on a phone, its function's first command a phone's).
void FindPhones()
{
    sNumPhones = 0;
    for (u32 i = 1; i < GTA2_COUNTOF(gScriptManager->mBasePointers) && sNumPhones < kMaxPhones; i++)
    {
        const SCR_CMD_HEADER* pCmd = gScriptManager->GetBasePointer(static_cast<u16>(i));
        if (!pCmd || pCmd->mType != SCRCMD_THREAD_DECLARE4)
        {
            continue;
        }
        const SCR_THREAD* pThread = static_cast<const SCR_THREAD*>(pCmd);
        const SCR_CMD_HEADER* pStep = gScriptManager->GetBasePointer(pThread->mThreadStartCmd);
        for (s32 step = 0; step < 4 && pStep; step++)
        {
            if (pStep->mType == SCRCMD_PHONE_TEMPLATE || pStep->mType == SCRCMD_DO_EASY_PHONE)
            {
                Phone& phone = sPhones[sNumPhones];
                phone.mpCmd = static_cast<const SCR_PHONE_TEMPLATE*>(pStep);
                phone.mObj = pThread->mCarOrPhoneIdx;
                phone.mEasy = pStep->mType == SCRCMD_DO_EASY_PHONE;
                if (PhoneGang(phone) && gScriptManager->FindStringById(phone.mpCmd->mMission1))
                {
                    sNumPhones++;
                }
                break;
            }
            pStep = pStep->mCmdNext > 0 ? gScriptManager->GetBasePointer(static_cast<u16>(pStep->mCmdNext)) : NULL;
        }
    }
}

void AddGang(Gang* pGang)
{
    for (s32 i = 0; i < sNumGangs; i++)
    {
        if (sGangs[i] == pGang)
        {
            return;
        }
    }
    if (sNumGangs < kMaxGangs)
    {
        sGangs[sNumGangs++] = pGang;
    }
}

const Player* LocalPlayer()
{
    return gGame_0x40 ? gGame_0x40->mLocalPlayer : NULL;
}
} // namespace

bool Refresh()
{
    sNumJobs = 0;
    sNumGangs = 0;
    if (!gScriptManager || !gGangPool_CA8 || !LocalPlayer() || IsNetworkGame())
    {
        return false;
    }
    FindPhones();

    // The jobs: each phone's first, then the second its template gives after it, in the phones' order.
    for (s32 p = 0; p < sNumPhones; p++)
    {
        AddJob(sPhones[p].mpCmd->mMission1, p);
    }
    for (s32 p = 0; p < sNumPhones; p++)
    {
        const u16 mission2 = sPhones[p].mEasy ? 0 : sPhones[p].mpCmd->mMission2;
        if (mission2 && gScriptManager->FindStringById(mission2))
        {
            AddJob(mission2, p);
        }
    }

    // Where they stand. A first job is passed once its flag is (the script's flag_passed_..., kept), or its phone dead;
    // a second once its own flag is (the template's mCounter3b, which the phone's thread sets from the job's), or all its
    // phones are dead. A second waits for a first of a phone that gives it; any job, for the respect its phone wants.
    for (s32 j = 0; j < sNumJobs; j++)
    {
        Job& job = sJobs[j];
        bool passed = true;
        s32 after = 0;
        for (s32 k = 0; k < 2; k++)
        {
            const s32 p = sJobPhones[j][k];
            if (p < 0)
            {
                continue;
            }
            const Phone& phone = sPhones[p];
            const bool first = phone.mpCmd->mMission1 == job.mMission;
            passed = passed && !(first ? Counter(phone.mpCmd->mCounter1) < 1 && !Dead(phone)
                                       : Counter(phone.mpCmd->mCounter3b) < 1 && !Dead(phone));
            if (!first)
            {
                for (s32 f = 0; f < sNumJobs; f++)
                {
                    if (sJobs[f].mMission == phone.mpCmd->mMission1 && after < 2)
                    {
                        job.mAfter[after++] = f;
                    }
                }
            }
        }
        job.mState = passed ? kPassed : kAvailable;
    }
    for (s32 j = 0; j < sNumJobs; j++)
    {
        Job& job = sJobs[j];
        if (job.mState == kPassed)
        {
            continue;
        }
        // A second job waits till a first before it is passed; then the respect.
        bool open = job.mAfter[0] == kNoJob;
        for (s32 k = 0; k < 2 && !open; k++)
        {
            open = job.mAfter[k] != kNoJob && sJobs[job.mAfter[k]].mState == kPassed;
        }
        if (!open)
        {
            job.mState = kLocked;
            continue;
        }
        job.mAfter[0] = job.mAfter[1] = kNoJob;
        job.mState = Respect(job.mpGang) >= job.mRespect ? kAvailable : kLocked;
    }

    // The gangs in the pool's order, those that give jobs.
    for (Gang* pGang = gGangPool_CA8->FirstGang(); pGang; pGang = gGangPool_CA8->NextGang())
    {
        for (s32 j = 0; j < sNumJobs; j++)
        {
            if (sJobs[j].mpGang == pGang)
            {
                AddGang(pGang);
                break;
            }
        }
    }
    return sNumJobs > 0;
}

s32 Count()
{
    return sNumJobs;
}

const Job& Get(s32 job)
{
    return sJobs[job];
}

s32 GangCount()
{
    return sNumGangs;
}

Gang* GangAt(s32 gang)
{
    return gang >= 0 && gang < sNumGangs ? sGangs[gang] : NULL;
}

s32 Respect(const Gang* pGang)
{
    const Player* pPlayer = LocalPlayer();
    return pGang && pPlayer ? pGang->GetRespectForPlayer(pPlayer->get_idx()) : 0;
}

bool Title(s32 job, wchar_t* pOut, s32 size)
{
    if (job < 0 || job >= sNumJobs || size < 2)
    {
        return false;
    }
    char key[16];
    snprintf(key, sizeof(key), "%u", sJobs[job].mTitle);
    if (sJobs[job].mTitle && gText_0x14 && gText_0x14->KeyExists(key))
    {
        wcsncpy(pOut, gText_0x14->Find(key), size - 1);
        pOut[size - 1] = 0;
        gText_0x14->StrToUpper(pOut);
        if (pOut[0])
        {
            return true;
        }
    }
    // Else the script's name, as wil_ym3 (the string's ".SCR" left out).
    str_table_entry* pName = gScriptManager ? gScriptManager->FindStringById(sJobs[job].mMission) : NULL;
    if (!pName)
    {
        return false;
    }
    s32 n = 0;
    for (const char* c = pName->get_name(); *c && *c != '.' && n < size - 1; c++)
    {
        pOut[n++] = static_cast<wchar_t>(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
    }
    pOut[n] = 0;
    return n > 0;
}

void WantedModels(s32 job, bool* pModels)
{
    memset(pModels, 0, 256 * sizeof(bool));
    if (job < 0 || job >= sNumJobs || !gScriptManager)
    {
        return;
    }
    ForMissionCommands(sJobs[job].mMission, [&](const SCR_TWO_PARAMS& cmd) {
        if ((cmd.mType == SCRCMD_IS_CHAR_IN_MODEL || cmd.mType == SCRCMD_CHECK_CAR_MODEL || cmd.mType == SCRCMD_SET_MODEL_WANTED) &&
            cmd.mSigned2 >= 0 && cmd.mSigned2 < 256)
        {
            pModels[cmd.mSigned2] = true;
        }
        return false;
    });
}

void MadeModels(s32 job, bool* pModels)
{
    memset(pModels, 0, 256 * sizeof(bool));
    if (job < 0 || job >= sNumJobs || !gScriptManager)
    {
        return;
    }
    // SCR_CAR_DATA_DEC: the model at 0x1C.
    ForMissionBytes(sJobs[job].mMission, [&](const u8* pCmd, u32 size) {
        u16 type;
        s16 model;
        memcpy(&type, pCmd + 2, sizeof(type));
        const bool made = (type >= SCRCMD_CAR_DECSET_2D && type <= SCRCMD_CAR_DECSET_3D_STR) ||
            (type >= SCRCMD_CREATE_CAR_2D && type <= SCRCMD_CREATE_CAR_3D_STR);
        if (made && size >= 0x1E)
        {
            memcpy(&model, pCmd + 0x1C, sizeof(model));
            if (model >= 0 && model < 256)
            {
                pModels[model] = true;
            }
        }
        return false;
    });
}

bool PhonePos(s32 job, f32* pX, f32* pY)
{
    const Player* pPlayer = LocalPlayer();
    const Ped* pPed = pPlayer ? pPlayer->GetActivePed() : NULL;
    if (job < 0 || job >= sNumJobs || !pPed)
    {
        return false;
    }
    const f32 px = pPed->get_cam_x().ToFloat(), py = pPed->get_cam_y().ToFloat();
    f32 best = -1;
    for (s32 k = 0; k < 2; k++)
    {
        const s32 p = sJobPhones[job][k];
        const Object* pObj = p >= 0 && !Dead(sPhones[p]) ? PhoneObject(sPhones[p]) : NULL;
        if (!pObj || !pObj->mSprite)
        {
            continue;
        }
        const f32 x = pObj->mSprite->GetXPos().ToFloat(), y = pObj->mSprite->GetYPos().ToFloat();
        const f32 d = (x - px) * (x - px) + (y - py) * (y - py);
        if (best < 0 || d < best)
        {
            best = d;
            *pX = x;
            *pY = y;
        }
    }
    return best >= 0;
}
} // namespace PortJobs
