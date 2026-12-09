#include "gun_fx.hpp"
#include "Car.hpp"
#include "Game.hpp"
#include "ObjectDefinitions.hpp"
#include "Ped.hpp"
#include "Weapon.hpp"
#include "char.hpp"
#include "ped_graphic_type.hpp"
#include "enums.hpp"
#include "rng.hpp"
#include "sprite.hpp"
#include "frame_loop.hpp"
#include "settings.hpp"
#include "twin_stick.hpp"
#include "view.hpp"
#include <math.h>
#include <string.h>

#if defined(GTA2_PORT_SDL)
void port_DrawParticles(s32 slot, s32 width, s32 height, const u32* pRgba, u32 version, const f32* pCorners, const u32* pColours,
                        s32 count, bool additive);
#endif

namespace PortGunFx
{
namespace
{
// Heat in shots: each shot adds one, it cools by kCool a second. The machine guns (10 shots a second) smoke after
// about 30 in a row, as the design document has it; slower guns cool as fast as they heat. Sizes in blocks, times in seconds.
const f32 kCool = 3.0f;
const f32 kHot = 20.0f, kMaxHeat = 33.0f;
// The smoke moves as the game's cigarette smoke (Particle_4C state 10, UpdateAttachedEmitter_state_9_10), a puff a tick
// at its 30 ticks a second, but lighter and gone in a second, hardly rising.
const f32 kTick = 1.0f / 30.0f;
const s32 kPuffTicks = 30;
const f32 kTrail = 20.0f; // puffs more a block the muzzle moves, so that a gun on the run leaves no gaps
const f32 kCasingLife = 12.0f, kCasingFade = 1.0f; // on the ground a while, as the game's blood (800 ticks)
const f32 kGravity = 6.0f;

const s32 kMaxGuns = 16;
const s32 kMaxPuffs = 512;
const s32 kMaxCasings = 48;
const s32 kMaxSeen = 64;

struct Gun
{
    const Sprite* mpSprite;
    s16 mId;
    const Weapon* mpWeapon; // NULL: a car's guns
    f32 mHeat; // at mLast
    f64 mLast;
    f32 mPuffs; // ticks of smoke due
    u32 mSeed, mCount;
    f32 mLastX[2], mLastY[2]; // the muzzles at the last frame that smoked
    bool mSmoked;
};

struct Puff
{
    f32 mX, mY, mZ;
    Ang16 mAngle; // the gun's when it came out
    f64 mBorn;
    u32 mSeed;
};

struct Casing
{
    f32 mX, mY, mZ, mVx, mVy, mVz; // mZ: its height above the ground
    f32 mGround;
    f64 mBorn;
    u32 mSeed;
    s32 mBounces;
    bool mFlat; // lying across its length, once landed
    bool mShell; // a shotgun's: red, with a brass end
    bool mSmall; // a 9 mm's: one texel
};

struct Seen
{
    const Sprite* mpSprite;
    s16 mId;
    s32 mTick;
};

Gun sGuns[kMaxGuns];
s32 sNumGuns;
Puff sPuffs[kMaxPuffs];
s32 sNumPuffs;
Casing sCasings[kMaxCasings];
s32 sNumCasings;
Seen sSeen[kMaxSeen];
s32 sNextSeen;
f64 sLastSeconds = -1.0;
u32 sShots;

// Hashed value in [0, 1) for item i of a seed.
f32 Hash(u32 seed, u32 i)
{
    u32 h = seed * 0x9E3779B1u ^ i * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return (h & 0xFFFFFF) / 16777216.0f;
}

f32 Clamp01(f32 v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

bool Alive(const Sprite* pSprite, s16 id)
{
    return pSprite->mInstanceId == id &&
           (pSprite->mSpriteTypeEnum == sprite_types_enum::ped_3 || pSprite->mSpriteTypeEnum == sprite_types_enum::car_2);
}

// A point of the shooter's, (x, y) in its own frame (y ahead), in the world.
void Place(const Sprite* pSprite, f32 x, f32 y, f32* pX, f32* pY)
{
    Fix16_Point p;
    p.x = Fix16(x);
    p.y = Fix16(y);
    p.RotateByAngle(pSprite->mRotation);
    *pX = pSprite->mXy.x.ToFloat() + p.x.ToFloat();
    *pY = pSprite->mXy.y.ToFloat() + p.y.ToFloat();
}

// The shooter's guns: their muzzles and ejection ports, and the side the casings fly to. A ped's as its muzzle
// flash is placed (Particle_4C::UpdateSkidOrScrapeSpark_state_40_41), a car's at its two front corners.
struct Muzzle
{
    f32 mX, mY, mPortX, mPortY, mSideX, mSideY, mAheadX, mAheadY;
};

s32 Muzzles(const Sprite* pSprite, Muzzle* pOut)
{
    f32 ox, oy;
    Place(pSprite, 0.0f, 0.0f, &ox, &oy);
    if (pSprite->mSpriteTypeEnum == sprite_types_enum::car_2)
    {
        const Car* pCar = pSprite->mCarBcPtr;
        const f32 halfW = pCar->GetCarWidth().ToFloat() * 0.5f - 1.0f / 32.0f;
        const f32 halfH = pCar->GetCarHeight().ToFloat() * 0.5f + 0.2f + 1.0f / 64.0f;
        for (s32 i = 0; i < 2; i++)
        {
            const f32 side = i ? -1.0f : 1.0f;
            Muzzle& m = pOut[i];
            Place(pSprite, side * halfW, halfH, &m.mX, &m.mY);
            Place(pSprite, side * halfW, halfH - 0.25f, &m.mPortX, &m.mPortY);
            Place(pSprite, side, 0.0f, &m.mSideX, &m.mSideY);
            Place(pSprite, 0.0f, 1.0f, &m.mAheadX, &m.mAheadY);
            m.mSideX -= ox, m.mSideY -= oy, m.mAheadX -= ox, m.mAheadY -= oy;
        }
        return 2;
    }
    const Char* pChar = pSprite->AsCharB4();
    if (!pChar)
    {
        return 0;
    }
    const Fix16_Point lead = PortTwinStick::ShotLead(pChar);
    const f32 lx = lead.x.ToFloat(), ly = lead.y.ToFloat();
    Muzzle& m = pOut[0];
    Place(pSprite, -0.05f, 0.2f, &m.mX, &m.mY);
    Place(pSprite, -0.09f, 0.06f, &m.mPortX, &m.mPortY);
    Place(pSprite, -1.0f, 0.0f, &m.mSideX, &m.mSideY);
    Place(pSprite, 0.0f, 1.0f, &m.mAheadX, &m.mAheadY);
    m.mX += lx, m.mY += ly, m.mPortX += lx, m.mPortY += ly;
    m.mSideX -= ox, m.mSideY -= oy, m.mAheadX -= ox, m.mAheadY -= oy;
    return 1;
}

// The weapon a ped holds, as Ped::GetWeaponFromPed picks it on foot; NULL for a car.
const Weapon* WeaponOf(const Sprite* pSprite)
{
    const Char* pChar = pSprite->mSpriteTypeEnum == sprite_types_enum::ped_3 ? pSprite->AsCharB4() : NULL;
    const Ped* pPed = pChar ? pChar->get_ped() : NULL;
    return pPed ? (pPed->mBf21C.bWeaponChosen ? pPed->mpWeapon : pPed->mSelectedWeapon) : NULL;
}

// Whether the gun is in the shooter's hands on screen: a car's always; a ped's while it holds that weapon and its frame
// shows a gun (Char::UpdateAnimState: walking or running armed, or standing while it fires).
bool InHand(const Gun& g)
{
    if (!Alive(g.mpSprite, g.mId))
    {
        return false;
    }
    if (!g.mpWeapon)
    {
        return true;
    }
    const Char* pChar = g.mpSprite->AsCharB4();
    const Ped* pPed = pChar ? pChar->get_ped() : NULL;
    if (!pPed || WeaponOf(g.mpSprite) != g.mpWeapon)
    {
        return false;
    }
    const s32 base = pPed->mGraphicType == ped_graphic_type::civilian_0 ? 0 : (pPed->mGraphicType == ped_graphic_type::cop_2 ? 316 : 158);
    const s32 frame = g.mpSprite->mTypeSpriteIdx - base;
    return (frame >= 37 && frame <= 52) || frame == 139;
}

f32 HeatAt(const Gun& g, f64 now)
{
    const f32 heat = g.mHeat - kCool * static_cast<f32>(now - g.mLast);
    return heat > 0.0f ? heat : 0.0f;
}

void Clear()
{
    sNumGuns = sNumPuffs = sNumCasings = 0;
}

void EmitPuffs(Gun& g, f64 now, f32 dt)
{
    if (HeatAt(g, now) < kHot || !InHand(g))
    {
        g.mPuffs = 0.0f;
        g.mSmoked = false;
        return;
    }
    Muzzle m[2];
    const s32 n = Muzzles(g.mpSprite, m);
    if (!g.mSmoked)
    {
        for (s32 i = 0; i < n; i++)
        {
            g.mLastX[i] = m[i].mX, g.mLastY[i] = m[i].mY;
        }
        g.mSmoked = true;
    }
    const f32 moved = n ? fminf(hypotf(m[0].mX - g.mLastX[0], m[0].mY - g.mLastY[0]), 1.0f) : 0.0f;
    const f32 due = dt / kTick + kTrail * moved;
    g.mPuffs += due;
    while (g.mPuffs >= 1.0f)
    {
        g.mPuffs -= 1.0f;
        const u32 k = g.mCount++;
        if (!n || sNumPuffs == kMaxPuffs)
        {
            continue;
        }
        // Anywhere on the way the muzzle came since the last frame, a little off it: a gun on the move leaves a ragged
        // trail, not a row of dots.
        const s32 i = k % n;
        const f32 along = Hash(g.mSeed, k * 4), a = Hash(g.mSeed, k * 4 + 1) * 6.2831853f, r = 0.02f * Hash(g.mSeed, k * 4 + 2);
        Puff& p = sPuffs[sNumPuffs++];
        p.mX = g.mLastX[i] + (m[i].mX - g.mLastX[i]) * along + r * cosf(a);
        p.mY = g.mLastY[i] + (m[i].mY - g.mLastY[i]) * along + r * sinf(a);
        p.mZ = g.mpSprite->mZpos.ToFloat();
        p.mAngle = g.mpSprite->mRotation;
        p.mBorn = now - g.mPuffs / due * dt;
        p.mSeed = g.mSeed ^ k * 0x27D4EB2Du;
    }
    for (s32 i = 0; i < n; i++)
    {
        g.mLastX[i] = m[i].mX, g.mLastY[i] = m[i].mY;
    }
}

void Update()
{
    const f64 now = PortFrameLoop::WorldSeconds();
    if (now < sLastSeconds - 0.001 || now - sLastSeconds > 2.0)
    {
        sNumPuffs = sNumCasings = 0;
    }
    const f32 dt = sLastSeconds < 0.0 ? 0.0f : fminf(fmaxf(static_cast<f32>(now - sLastSeconds), 0.0f), 0.25f);
    sLastSeconds = now;

    s32 kept = 0;
    for (s32 i = 0; i < sNumGuns; i++)
    {
        Gun g = sGuns[i];
        EmitPuffs(g, now, dt);
        if (HeatAt(g, now) > 0.0f)
        {
            sGuns[kept++] = g;
        }
    }
    sNumGuns = kept;

    kept = 0;
    for (s32 i = 0; i < sNumPuffs; i++)
    {
        if (now - sPuffs[i].mBorn < kPuffTicks * kTick)
        {
            sPuffs[kept++] = sPuffs[i];
        }
    }
    sNumPuffs = kept;

    kept = 0;
    for (s32 i = 0; i < sNumCasings; i++)
    {
        Casing c = sCasings[i];
        if (now - c.mBorn >= kCasingLife)
        {
            continue;
        }
        c.mX += c.mVx * dt;
        c.mY += c.mVy * dt;
        if (c.mZ > 0.0f || c.mVz > 0.0f)
        {
            c.mVz -= kGravity * dt;
            c.mZ += c.mVz * dt;
            if (c.mZ <= 0.0f)
            {
                // Two bounces, each lower, then it slides to a stop.
                c.mZ = 0.0f;
                c.mVz = c.mBounces < 2 ? -c.mVz * (c.mBounces ? 0.25f : 0.35f) : 0.0f;
                c.mVz = c.mVz > 0.15f ? c.mVz : 0.0f;
                c.mVx *= 0.55f;
                c.mVy *= 0.55f;
                c.mBounces++;
            }
        }
        else if (c.mVx != 0.0f || c.mVy != 0.0f)
        {
            const f32 slow = expf(-6.0f * dt);
            c.mVx *= slow;
            c.mVy *= slow;
            if (c.mVx * c.mVx + c.mVy * c.mVy < 0.03f * 0.03f)
            {
                c.mVx = c.mVy = 0.0f;
            }
        }
        sCasings[kept++] = c;
    }
    sNumCasings = kept;
}

s32 LayerOf(f32 z)
{
    const s32 layer = static_cast<s32>(floorf(z));
    return layer < 1 ? 1 : (layer > 7 ? 7 : layer);
}

// One tick of a puff's drift, as state 10 moves it in a shorter life: 3/1024 of a block along the gun, then turned by
// up to about 115 degrees (Fix16_To_Ang16 of -2 to 1), then 1/1024 a tick the way its own sprite faces (angle 0, the
// same for all: the wind), rising slightly.
void Step(const Puff& p, s32 tick, f32* pDx, f32* pDy, f32* pDz)
{
    Ang16 angle = p.mAngle;
    Fix16 radius = Fix16(3.0f / 1024.0f);
    if (tick > 6 && tick < 18)
    {
        static const s32 kJitter[8] = {-2, -1, -1, 0, 0, 0, 1, 1}; // (get_int(8) - 4) / 2
        angle = angle + Ang16::Fix16_To_Ang16(Fix16(kJitter[static_cast<s32>(Hash(p.mSeed, tick) * 8.0f)]));
    }
    else if (tick >= 18)
    {
        angle = Ang16(0);
        radius = Fix16(1.0f / 1024.0f);
    }
    Fix16 x, y;
    Ang16::PolarToCartesian_41FC20(angle, radius, x, y);
    *pDx = x.ToFloat();
    *pDy = y.ToFloat();
    *pDz = tick > 6 ? 0.005f : 0.0f;
}

// The game's single texel of smoke (code_obj + 17, its whole texel once state 10 sets it), fainter than its 20, 10 then 5.
void DrawPuff(const Puff& p, f64 now)
{
    static Sprite sSprite;
    static SpriteShape sShape;
    const f32 ticks = static_cast<f32>(now - p.mBorn) / kTick;
    const s32 whole = static_cast<s32>(ticks);
    f32 x = p.mX, y = p.mY, z = p.mZ, dx = 0.0f, dy = 0.0f, dz = 0.0f;
    for (s32 t = 1; t <= whole + 1 && t <= kPuffTicks; t++)
    {
        Step(p, t, &dx, &dy, &dz);
        const f32 part = t <= whole ? 1.0f : ticks - whole;
        x += dx * part, y += dy * part, z += dz * part;
    }
    const f32 kMaxZ = 8.0f - 1.0f / 64.0f;
    sSprite.mpVisualShape = &sShape;
    sSprite.mSpriteTypeEnum = sprite_types_enum::code_obj2_8;
    sSprite.mPaletteType = palette_types_enum::sprites_2;
    sSprite.mTypeSpriteIdx = gObjectDefinitions->mDef112BaseSpriteIdx + 17;
    sSprite.SetBlendAndAlpha(1, whole < 6 ? 10 : (whole < 18 ? 6 : 3));
    sSprite.mRotation = Ang16(0);
    sSprite.mXy.x = Fix16(x);
    sSprite.mXy.y = Fix16(y);
    sSprite.mZpos = Fix16(z < kMaxZ ? z : kMaxZ);
    sSprite.UpdateDimensionsFromSpriteIndex();
    sShape.mBboxUpToDate = false;
    sSprite.Draw();
}

#if defined(GTA2_PORT_SDL)
const s32 kTex = 4;
u32 sWhite[kTex * kTex];
f32 sCorners[kMaxCasings * 3 * 28];
u32 sColours[kMaxCasings * 3];

// A casing: two of the game's texels on whole pixels (a 9 mm's one), its open end lighter (a shotgun's shell red with
// a brass end), turning end over end in the air over a texel of shadow on the ground, lying either way once it lands.
// Lit as the sprites are.
void Texel(s32 count, f32 left, f32 top, f32 size, const Casing& c, f32 z, u32 colour)
{
    const f32 px[4] = {left, left + size, left + size, left}, py[4] = {top, top, top + size, top + size};
    const f32 half = 1.0f / 128.0f;
    const f32 wx[4] = {-half, half, half, -half}, wy[4] = {-half, -half, half, half};
    for (s32 k = 0; k < 4; k++)
    {
        f32* o = &sCorners[(count * 4 + k) * 7];
        o[0] = px[k];
        o[1] = py[k];
        o[2] = (k == 1 || k == 2) ? 1.0f : 0.0f;
        o[3] = k >= 2 ? 1.0f : 0.0f;
        o[4] = c.mX + wx[k];
        o[5] = c.mY + wy[k];
        o[6] = z;
    }
    sColours[count] = colour;
}

// The casings in the air (above the sprites, as the gun they leave) or on the ground with the shadows of those in the
// air (under the sprites).
s32 BuildCasings(s32 layer, f64 now, bool air)
{
    s32 count = 0;
    for (s32 i = 0; i < sNumCasings; i++)
    {
        const Casing& c = sCasings[i];
        if (LayerOf(c.mGround) != layer)
        {
            continue;
        }
        const f32 age = static_cast<f32>(now - c.mBorn);
        const u32 a = static_cast<u32>(Clamp01((kCasingLife - age) / kCasingFade) * 255.0f);
        if (!a)
        {
            continue;
        }
        f32 sx, sy, ex, ey;
        PortView::GroundToScreen(c.mX, c.mY, c.mGround, &sx, &sy);
        PortView::GroundToScreen(c.mX + 1.0f / 64.0f, c.mY, c.mGround, &ex, &ey);
        const f32 texel = fmaxf(floorf(ex - sx + 0.5f), 1.0f);
        // Its height drawn as a rise up the screen over its shadow, as top-down games fake it.
        const bool inAir = c.mZ > 0.0f;
        if (inAir && !air)
        {
            Texel(count++, floorf(sx), floorf(sy), texel, c, c.mGround, (a / 2) << 24);
        }
        if (inAir != air)
        {
            continue;
        }
        sy -= floorf(c.mZ * 64.0f + 0.5f) * texel;
        const bool flying = c.mVx != 0.0f || c.mVy != 0.0f;
        const s32 turn = flying ? static_cast<s32>(age * (inAir ? 16.0f : 8.0f)) : 0;
        const bool across = flying ? (turn & 1) != 0 : c.mFlat;
        const bool flipped = flying ? (turn & 2) != 0 : Hash(c.mSeed, 3) < 0.5f;
        const f32 left = floorf(sx - (across ? texel : 0.5f * texel) + 0.5f), top = floorf(sy - (across ? 0.5f * texel : texel) + 0.5f);
        const u32 open = flying ? 0x9C8248u : 0x806A3Cu;
        const u32 body = c.mShell ? (flying ? 0x7C2818u : 0x5E2014u) : (flying ? 0x806432u : 0x66502Au);
        if (c.mSmall)
        {
            Texel(count++, floorf(sx - 0.5f * texel + 0.5f), floorf(sy - 0.5f * texel + 0.5f), texel, c, c.mGround,
                  a << 24 | (flipped ? body : open));
            continue;
        }
        const f32 ox = across ? texel : 0.0f, oy = across ? 0.0f : texel;
        Texel(count++, left, top, texel, c, c.mGround, a << 24 | (flipped ? body : open));
        Texel(count++, left + ox, top + oy, texel, c, c.mGround, a << 24 | (flipped ? open : body));
    }
    return count;
}
#endif
} // namespace

void Shot(const Sprite* pShooter)
{
    if (!PortSettings::GunEffects() || !pShooter || !gObjectDefinitions)
    {
        return;
    }
    // A network client simulates some ticks again: a shot it already saw comes back with the same tick.
    const s32 tick = gpRng ? gpRng->get_cur_rng() : 0;
    for (s32 i = 0; i < kMaxSeen; i++)
    {
        if (sSeen[i].mpSprite == pShooter && sSeen[i].mId == pShooter->mInstanceId && sSeen[i].mTick == tick)
        {
            return;
        }
    }
    const Seen seen = {pShooter, pShooter->mInstanceId, tick};
    sSeen[sNextSeen] = seen;
    sNextSeen = (sNextSeen + 1) % kMaxSeen;
    if (!Alive(pShooter, pShooter->mInstanceId))
    {
        return;
    }

    const f64 now = PortFrameLoop::WorldSeconds();
    const Weapon* pWeapon = WeaponOf(pShooter);
    Gun* pGun = NULL;
    for (s32 i = 0; i < sNumGuns && !pGun; i++)
    {
        pGun = sGuns[i].mpSprite == pShooter && sGuns[i].mId == pShooter->mInstanceId && sGuns[i].mpWeapon == pWeapon ? &sGuns[i] : NULL;
    }
    if (!pGun)
    {
        if (sNumGuns == kMaxGuns)
        {
            return;
        }
        pGun = &sGuns[sNumGuns++];
        pGun->mpSprite = pShooter;
        pGun->mId = pShooter->mInstanceId;
        pGun->mpWeapon = pWeapon;
        pGun->mHeat = 0.0f;
        pGun->mLast = now;
        pGun->mPuffs = 0.0f;
        pGun->mSeed = static_cast<u32>(reinterpret_cast<uintptr_t>(pShooter) >> 3) * 2654435761u ^ static_cast<u16>(pShooter->mInstanceId);
        pGun->mCount = 0;
        pGun->mSmoked = false;
    }
    pGun->mHeat = fminf(HeatAt(*pGun, now) + 1.0f, kMaxHeat);
    pGun->mLast = now;

    // The guns that fire bullets throw out casings, not the rocket launcher.
    if (pWeapon && pWeapon->mWeaponType == weapon_type::rocket)
    {
        return;
    }
    Muzzle m[2];
    const s32 n = Muzzles(pShooter, m);
    const f32 ground = pShooter->mZpos.ToFloat();
    for (s32 i = 0; i < n; i++)
    {
        const u32 k = sShots++;
        if (sNumCasings == kMaxCasings)
        {
            memmove(&sCasings[0], &sCasings[1], (kMaxCasings - 1) * sizeof(Casing)); // the oldest goes
            sNumCasings--;
        }
        Casing& c = sCasings[sNumCasings++];
        const f32 speed = 0.45f + 0.25f * Hash(0xCA5Eu, k * 4);
        const f32 back = 0.1f + 0.3f * Hash(0xCA5Eu, k * 4 + 1);
        c.mX = m[i].mPortX;
        c.mY = m[i].mPortY;
        c.mZ = 0.02f;
        c.mGround = ground;
        c.mVx = m[i].mSideX * speed - m[i].mAheadX * back;
        c.mVy = m[i].mSideY * speed - m[i].mAheadY * back;
        c.mVz = 0.5f + 0.3f * Hash(0xCA5Eu, k * 4 + 2);
        c.mBorn = now;
        c.mSeed = 0xCA5Eu ^ k * 0x165667B1u;
        c.mBounces = 0;
        c.mFlat = Hash(0xCA5Eu, k * 4 + 3) < 0.5f;
        c.mShell = pWeapon && pWeapon->mWeaponType == weapon_type::shotgun;
        c.mSmall = pWeapon && !c.mShell;
    }
}

bool On(s32 layer)
{
    if (!PortSettings::GunEffects() || !gGame_0x40 || !gGame_0x40->mDrawPlayer || !gObjectDefinitions || layer < 1 || layer > 7)
    {
        Clear();
        return false;
    }
    return true;
}

void DrawCasings(s32 layer, bool air)
{
#if defined(GTA2_PORT_SDL)
    static bool sTexture;
    if (!sTexture)
    {
        for (s32 i = 0; i < kTex * kTex; i++)
        {
            sWhite[i] = 0xFFFFFFFFu;
        }
        sTexture = true;
    }
    const s32 count = BuildCasings(layer, PortFrameLoop::WorldSeconds(), air);
    if (count)
    {
        port_DrawParticles(2, kTex, kTex, sWhite, 1, sCorners, sColours, count, false);
    }
#endif
}

void DrawGround(s32 layer)
{
    if (!On(layer))
    {
        return;
    }
    if (layer == 1)
    {
        Update();
    }
    DrawCasings(layer, false);
}

void DrawLayer(s32 layer)
{
    if (!On(layer))
    {
        return;
    }
    const f64 now = PortFrameLoop::WorldSeconds();
    for (s32 i = 0; i < sNumPuffs; i++)
    {
        if (LayerOf(sPuffs[i].mZ) == layer)
        {
            DrawPuff(sPuffs[i], now);
        }
    }
    DrawCasings(layer, true);
}
} // namespace PortGunFx
