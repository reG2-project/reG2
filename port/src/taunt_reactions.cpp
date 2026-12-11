#include "taunt_reactions.hpp"
#include "Char_Pool.hpp"
#include "Frontend.hpp"
#include "Game.hpp"
#include "Ped.hpp"
#include "Player.hpp"
#include "char.hpp"
#include "enums.hpp"
#include "fix16.hpp"
#include "ped_voice_event.hpp"
#include "rng.hpp"
#include "saves.hpp"
#include "settings.hpp"
#include "winmain.hpp"

namespace PortTauntReactions
{
namespace
{
// Who hears it: within this many blocks across and on about the same floor.
const s32 kReach = 3;
// The nearest this many answer a taunt: a whole crowd at once would drown it.
const s32 kMaxVoices = 2;
// An answer comes this many steps after the taunt (the burp is heard first), the second voice a little after the first.
const s32 kFirstDelay = 9;
const s32 kNextDelay = 7;
// An answer not given this many steps after it was due (the player went into a car, the level ended) is forgotten.
const s32 kStale = 60;
// The taunts a ped puts up with in a row, each within kForgetAfter steps (20 s) of the one before: an ordinary ped moves
// away at the third, the law and gang members come to punch him at the fifth, and an armed gang member pulls his gun at
// the eighth.
const s32 kWalkOffAt = 3;
const s32 kPunchAt = 5;
const s32 kWeaponAt = 8;
const s32 kForgetAfter = 600;

// What a ped does besides answering.
enum Act
{
    kSay,
    kWalkOff,
    kPunch,
    kWeapon,
};

// The peds who heard a taunt lately, by Ped::mId: a ped's slot in the pool is soon another's.
struct Annoyed
{
    u32 mId;
    s32 mCount;
    s32 mLastStep;
    bool mUsed;
};
const s32 kMaxAnnoyed = 32;
Annoyed sAnnoyed[kMaxAnnoyed];

// The answers still to come.
struct Answer
{
    u32 mId;
    s32 mDueStep;
    bool mSpeak;
    Act mAct;
    bool mUsed;
};
const s32 kMaxAnswers = 8;
Answer sAnswers[kMaxAnswers];

s32 Step()
{
    return gpRng ? gpRng->get_cur_rng() : 0;
}

// Single player, in play, with the option: a network game's server only gets the players' input bits, and a
// recording (the attract demo too) was made with the original's peds.
bool Active()
{
    return PortSettings::TauntReactions() && gGame_0x40 && !gFrontend && gGame_0x40->mNumPlayers == 1 &&
        !bStartNetworkGame && !PortSaves::Replaying();
}

bool Listening(const Ped* pPed, const Ped* pPlayerPed)
{
    return pPed && pPed != pPlayerPed && !pPed->is_player() && pPed->IsActive() && !pPed->isDead() &&
        !pPed->IsOnFire() && !pPed->mCar && pPed->mGameObject && pPed->mOccupation != ped_ocupation_enum::empty &&
        pPed->mOccupation != ped_ocupation_enum::dummy_driver_4;
}

// A ped on the pavement with nothing to do: the original's ambient ped, as the one a punch sends running
// (Ped::HandleClosePedInteraction). Not one a script made, nor one in a group (the player's followers too), a gang or a job.
bool Ordinary(const Ped* pPed)
{
    return pPed->mPedType == ped_type::dummy_3 && pPed->mOccupation == ped_ocupation_enum::dummy &&
        pPed->mThreatReaction == threat_reaction_enum::run_away_3 && !pPed->mPedGroup && !pPed->mpGang &&
        pPed->mObjective == objectives_enum::no_obj_0 && pPed->mInternalObjective == objectives_enum::no_obj_0 &&
        !pPed->mBf21C.bPanicking;
}

// The law on foot and gang members, who stand up to him: not one a script made (a job's), nor his own followers.
bool Law(const Ped* pPed)
{
    return pPed->IsLawEnforcement() && pPed->mThreatReaction == threat_reaction_enum::react_as_emergency_1;
}

bool Tough(const Ped* pPed, const Ped* pPlayerPed)
{
    if (pPed->mPedType == ped_type::script_created_5 || (pPed->mPedGroup && pPed->mPedGroup == pPlayerPed->mPedGroup))
    {
        return false;
    }
    return Law(pPed) || (pPed->mpGang && pPed->mpGang != pPlayerPed->mpGang);
}

// Already after him with this, or worse: a punch is no news to one who shoots.
bool AttackingWith(const Ped* pPed, const Ped* pPlayerPed, s32 objective)
{
    if (!pPed->mBf21C.bPanicking || pPed->mInternalTargetPed != pPlayerPed)
    {
        return false;
    }
    return pPed->mInternalObjective == objectives_enum::kill_char_on_foot_20 ||
        (objective == objectives_enum::punch_char_23 && pPed->mInternalObjective == objectives_enum::punch_char_23);
}

Ped* FindPed(u32 id)
{
    for (Ped* pPed = gPedPool ? gPedPool->mPool.GetFirstUsed() : NULL; pPed; pPed = pPed->mpNext)
    {
        if (pPed->mId == id)
        {
            return pPed;
        }
    }
    return NULL;
}

// One more taunt heard: how many in a row, the earlier ones forgotten after kForgetAfter steps.
s32 Annoy(u32 id, s32 step)
{
    Annoyed* pFree = NULL;
    Annoyed* pOldest = NULL;
    for (s32 i = 0; i < kMaxAnnoyed; i++)
    {
        Annoyed& a = sAnnoyed[i];
        const bool stale = !a.mUsed || step < a.mLastStep || step - a.mLastStep > kForgetAfter;
        if (a.mUsed && a.mId == id)
        {
            a.mCount = stale ? 1 : a.mCount + 1;
            a.mLastStep = step;
            return a.mCount;
        }
        if (stale && !pFree)
        {
            pFree = &a;
        }
        if (!pOldest || a.mLastStep < pOldest->mLastStep)
        {
            pOldest = &a;
        }
    }
    Annoyed* pSlot = pFree ? pFree : pOldest;
    pSlot->mId = id;
    pSlot->mCount = 1;
    pSlot->mLastStep = step;
    pSlot->mUsed = true;
    return 1;
}

void Forget(u32 id)
{
    for (s32 i = 0; i < kMaxAnnoyed; i++)
    {
        if (sAnnoyed[i].mUsed && sAnnoyed[i].mId == id)
        {
            sAnnoyed[i].mUsed = false;
        }
    }
}

void Queue(u32 id, s32 dueStep, bool speak, Act act)
{
    Answer* pSlot = NULL;
    for (s32 i = 0; i < kMaxAnswers; i++)
    {
        if (sAnswers[i].mUsed && sAnswers[i].mId == id)
        {
            // Already about to answer: the later taunt can only make it worse.
            sAnswers[i].mSpeak = sAnswers[i].mSpeak || speak;
            sAnswers[i].mAct = act > sAnswers[i].mAct ? act : sAnswers[i].mAct;
            return;
        }
        if (!sAnswers[i].mUsed && !pSlot)
        {
            pSlot = &sAnswers[i];
        }
    }
    if (pSlot)
    {
        pSlot->mId = id;
        pSlot->mDueStep = dueStep;
        pSlot->mSpeak = speak;
        pSlot->mAct = act;
        pSlot->mUsed = true;
    }
}

// The peds in reach hear it: the ordinary ones remember it, the nearest answer it.
void Heard(Ped* pPlayerPed, s32 step)
{
    struct Hearer
    {
        Ped* mpPed;
        Fix16 mDistance;
        bool mActs;
        Act mAct;
    };
    const s32 kMaxHearers = 16;
    Hearer hearers[kMaxHearers];
    s32 count = 0;

    const Fix16 reach = Fix16(kReach);
    const Fix16 floor = Fix16(1);
    for (Ped* pPed = gPedPool ? gPedPool->mPool.GetFirstUsed() : NULL; pPed; pPed = pPed->mpNext)
    {
        if (!Listening(pPed, pPlayerPed) || Fix16::Abs(pPed->mCam.z - pPlayerPed->mCam.z) >= floor)
        {
            continue;
        }
        const Fix16 distance = Fix16::MaxAbsDistance(pPed->mCam.x, pPed->mCam.y, pPlayerPed->mCam.x, pPlayerPed->mCam.y);
        if (distance > reach)
        {
            continue;
        }
        Act act = kSay;
        if (Ordinary(pPed))
        {
            if (Annoy(pPed->mId, step) >= kWalkOffAt)
            {
                act = kWalkOff;
                Forget(pPed->mId);
            }
        }
        else if (Tough(pPed, pPlayerPed))
        {
            const s32 taunts = Annoy(pPed->mId, step);
            if (taunts >= kWeaponAt && !Law(pPed) && pPed->mSelectedWeapon)
            {
                act = kWeapon;
            }
            else if (taunts >= kPunchAt)
            {
                act = kPunch;
            }
            // The law's punch is an arrest (Ped::MeleeAttackStateMachine): a clean slate after it.
            if (act == kPunch && Law(pPed))
            {
                Forget(pPed->mId);
            }
        }

        // Kept nearest first, the ones doing something before the others: they say something as they do.
        Hearer h = {pPed, distance, act != kSay, act};
        s32 at = count < kMaxHearers ? count++ : kMaxHearers;
        while (at > 0 && (h.mActs > hearers[at - 1].mActs ||
                          (h.mActs == hearers[at - 1].mActs && h.mDistance < hearers[at - 1].mDistance)))
        {
            if (at < kMaxHearers)
            {
                hearers[at] = hearers[at - 1];
            }
            at--;
        }
        if (at < kMaxHearers)
        {
            hearers[at] = h;
        }
    }

    // The first kMaxVoices speak, one after the other; any more doing something act when the last one speaks.
    s32 due = step + kFirstDelay;
    for (s32 i = 0; i < count; i++)
    {
        const bool speak = i < kMaxVoices;
        if (speak || hearers[i].mActs)
        {
            Queue(hearers[i].mpPed->mId, due, speak, hearers[i].mAct);
            due += speak && i + 1 < kMaxVoices ? kNextDelay : 0;
        }
    }
}

// Away from the player, as a punched ped runs (Ped::HandleClosePedInteraction) and as a scared one turns (Ped::Threat_Reaction_AI):
// Ped::FleeFromPedTillSafe takes him 6 blocks off, back on the pavement, then he walks on.
void WalkOff(Ped* pPed, Ped* pPlayerPed)
{
    pPed->SetObjective2(objectives_enum::flee_char_on_foot_till_safe_2);
    pPed->SetInternalTargetPed(pPlayerPed);
    pPed->mTargetFacingAngle =
        Fix16::atan2_fixed(pPed->mCam.y - pPlayerPed->get_cam_y(), pPed->mCam.x - pPlayerPed->get_cam_x());
    pPed->mGameObject->set_rotation(pPed->mTargetFacingAngle);
    pPed->SetPanicking();
}

// As a ped hit by him turns on him (Ped::ReactToAttacker), with the weapon chosen here: punch_char_23 with the fists
// whatever he carries, kill_char_on_foot_20 with his gun. The objectives end as the game's own do: a punch that knocks
// the player down (the law's busts him), a gun when he dies or gets away.
void Attack(Ped* pPed, Ped* pPlayerPed, s32 objective)
{
    if (AttackingWith(pPed, pPlayerPed, objective))
    {
        return;
    }
    pPed->mObjectiveTimer = 0;
    pPed->SetObjective2(objective);
    pPed->SetInternalTargetPed(pPlayerPed);
    pPed->SetPanicking();
}

void Respond(const Answer& answer, Ped* pPlayerPed)
{
    Ped* pPed = FindPed(answer.mId);
    if (!Listening(pPed, pPlayerPed))
    {
        return;
    }
    // Whatever else he has to say (a cry, a cop's shout) comes first.
    if (answer.mSpeak && pPed->mVoiceEvent == 0)
    {
        pPed->SetVoiceEventIfNotOnFire(ped_voice_event::port_taunt_reaction_40);
    }
    if (pPlayerPed->isDead())
    {
        return;
    }
    switch (answer.mAct)
    {
        case kWalkOff:
            if (Ordinary(pPed))
            {
                WalkOff(pPed, pPlayerPed);
            }
            break;
        case kPunch:
            if (Tough(pPed, pPlayerPed))
            {
                Attack(pPed, pPlayerPed, objectives_enum::punch_char_23);
            }
            break;
        case kWeapon:
            if (Tough(pPed, pPlayerPed) && !Law(pPed))
            {
                Attack(pPed, pPlayerPed, pPed->mSelectedWeapon ? objectives_enum::kill_char_on_foot_20 : objectives_enum::punch_char_23);
            }
            break;
        default:
            break;
    }
}
} // namespace

void PedControls(Ped* pPlayerPed, bool taunted)
{
    if (!pPlayerPed || !Active())
    {
        for (s32 i = 0; i < kMaxAnswers; i++)
        {
            sAnswers[i].mUsed = false;
        }
        return;
    }

    const s32 step = Step();
    // The original's taunt: no sound from a ped on fire (Ped::SetVoiceEventIfNotOnFire), nor from one without a sprite.
    if (taunted && pPlayerPed->mGameObject && !pPlayerPed->IsOnFire())
    {
        Heard(pPlayerPed, step);
    }

    for (s32 i = 0; i < kMaxAnswers; i++)
    {
        Answer& answer = sAnswers[i];
        if (!answer.mUsed)
        {
            continue;
        }
        // A new game counts its steps from 0 again.
        if (step < answer.mDueStep - kFirstDelay - kMaxVoices * kNextDelay || step > answer.mDueStep + kStale)
        {
            answer.mUsed = false;
        }
        else if (step >= answer.mDueStep)
        {
            answer.mUsed = false;
            Respond(answer, pPlayerPed);
        }
    }
}

s32 Sample(bool law, u32 random)
{
    // The law: its own shouts (voice event 17, at a chase). The others: what drivers shout when blocked or honking
    // (sound_obj's car sound events 1 to 3, the peds' voice events 9 to 11), 257 to 271.
    return law ? 285 + static_cast<s32>(random % 14) : 257 + static_cast<s32>(random % 15);
}
} // namespace PortTauntReactions
