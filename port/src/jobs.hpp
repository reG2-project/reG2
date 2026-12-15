// The district's jobs as the pause menu's JOBS lists them, read from its script as it runs: each gang phone's thread
// (THREAD_DECLARE4 on the phone, then PHONE_TEMPLATE or DO_EASY_PHONE) names the gang, the respect wanted, the first
// job and, on a template, the one after it, which the gang's other phone of that colour may share; the jobs' titles
// are their scripts' first DISPLAY_MESSAGE of type 0 (as RETRY's, retry.cpp), from the scripts preloaded with the
// district's. Nothing is kept of a district: Refresh reads it again, as the pause menu opens.
#pragma once

#include "types.hpp"

class Gang;

namespace PortJobs
{
enum State
{
    kAvailable,
    kLocked,
    kPassed,
};

const s32 kNoJob = -1;

struct Job
{
    u16 mMission; // its name's string id in the district's script
    u16 mTitle; // its title's text key, 0 if none
    Gang* mpGang;
    s32 mColour; // the phone's: 3 green, 1 yellow, 2 red, as the game's arrows (GetPhoneTypeFromObjModel)
    State mState;
    // Locked: the job before it, if not passed yet (one of up to two, on the phones that give it); the respect wanted.
    s32 mAfter[2];
    s32 mRespect;
};

// Reads the district's jobs and where they stand; false if it has none (a network game, a bonus stage).
bool Refresh();
s32 Count();
const Job& Get(s32 job);
// The gangs that give jobs, in the gang pool's order.
s32 GangCount();
Gang* GangAt(s32 gang);
// The player's respect with that gang.
s32 Respect(const Gang* pGang);
// The title in the game's language, else the job's script's name; false if none.
bool Title(s32 job, wchar_t* pOut, s32 size);
// The car models its script asks for (IS_CHAR_IN_MODEL, CHECK_CAR_MODEL, SET_MODEL_WANTED): pModels, 256 of them, true.
void WantedModels(s32 job, bool* pModels);
// The car models a job's script makes (CAR_DECSET, CREATE_CAR), the same way.
void MadeModels(s32 job, bool* pModels);
// The phone that gives it nearest the player, alive; false if none.
bool PhonePos(s32 job, f32* pX, f32* pY);
} // namespace PortJobs
