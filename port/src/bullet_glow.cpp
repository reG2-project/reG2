#include "bullet_glow.hpp"
#include "Object_5C.hpp"
#include "enums.hpp"
#include "settings.hpp"
#include "sprite.hpp"
#include "view.hpp"
#include <math.h>
#include <string.h>

#if defined(GTA2_PORT_SDL)
EXTERN_GLOBAL(s32, window_height);
void port_DrawParticles(s32 slot, s32 width, s32 height, const u32* pRgba, u32 version, const f32* pCorners, const u32* pColours,
                        s32 count, bool additive);

namespace
{
const s32 kCell = 32;
const s32 kAtlasW = kCell * 2;
const s32 kAtlasH = kCell;
u32 sPixels[kAtlasW * kAtlasH];
bool sTexture;

void MakeTexture()
{
    const f32 step = 2.0f / kCell;
    for (s32 y = 0; y < kCell; y++)
    {
        for (s32 x = 0; x < kCell; x++)
        {
            const f32 dx = (x + 0.5f) * step - 1.0f;
            const f32 dy = (y + 0.5f) * step - 1.0f;
            const f32 r = sqrtf(dx * dx + dy * dy);
            const f32 glow = r >= 1.0f ? 0.0f : powf(1.0f - r, 2.2f);
            u32 v = static_cast<u32>(glow * 0.7f * 255.0f + 0.5f);
            sPixels[y * kAtlasW + x] = v * 0x01010101u;

            const f32 u = (x + 0.5f) / kCell;
            const f32 side = 1.0f - fabsf(u * 2.0f - 1.0f);
            const f32 fade = 1.0f - (y + 0.5f) / kCell;
            v = static_cast<u32>(side * side * fade * fade * 0.7f * 255.0f + 0.5f);
            sPixels[y * kAtlasW + kCell + x] = v * 0x01010101u;
        }
    }
}

void AddQuad(f32* pOut, const f32* pX, const f32* pY, const f32* pU, const f32* pV, f32 wx, f32 wy, f32 wz)
{
    for (s32 i = 0; i < 4; i++)
    {
        f32* p = &pOut[i * 7];
        p[0] = pX[i];
        p[1] = pY[i];
        p[2] = pU[i];
        p[3] = pV[i];
        p[4] = wx;
        p[5] = wy;
        p[6] = wz;
    }
}
} // namespace
#endif

namespace
{
const s32 kMaxTrails = 64;
struct Trail
{
    const Sprite* mpSprite;
    s16 mId;
    f32 mX, mY;
};
Trail sTrails[kMaxTrails];
s32 sNextTrail;
} // namespace

namespace PortBulletGlow
{
bool IsTracerModel(s32 model)
{
    switch (model)
    {
        case objects::shotgun_bullet_192:
        case objects::machine_gun_bullet_254:
        case objects::pistol_bullet_265:
        case objects::electrobaton_bullet_277:
            return true;
        default:
            return false;
    }
}

f32 TrailLength(const Sprite* pSprite)
{
    const f32 x = pSprite->mXy.x.ToFloat();
    const f32 y = pSprite->mXy.y.ToFloat();
    Trail* pTrail = NULL;
    for (s32 i = 0; i < kMaxTrails && !pTrail; i++)
    {
        if (sTrails[i].mpSprite == pSprite && sTrails[i].mId == pSprite->mInstanceId)
        {
            pTrail = &sTrails[i];
        }
    }
    if (!pTrail)
    {
        pTrail = &sTrails[sNextTrail];
        sNextTrail = (sNextTrail + 1) % kMaxTrails;
        pTrail->mpSprite = pSprite;
        pTrail->mId = pSprite->mInstanceId;
        pTrail->mX = x;
        pTrail->mY = y;
        return 0.0f;
    }
    const f32 dx = x - pTrail->mX;
    const f32 dy = y - pTrail->mY;
    return fminf(sqrtf(dx * dx + dy * dy), kTrailLength);
}

void Reset()
{
    memset(sTrails, 0, sizeof(sTrails));
    sNextTrail = 0;
}

void Draw(const Sprite* pSprite)
{
#if defined(GTA2_PORT_SDL)
    if (!PortSettings::BulletGlow())
    {
        return;
    }
    const Object* pObj = pSprite->AsObject2C();
    if (!pObj || !IsTracerModel(pObj->mModel))
    {
        return;
    }
    if (!sTexture)
    {
        MakeTexture();
        sTexture = true;
    }

    f32 cx = 0.0f, cy = 0.0f;
    for (s32 i = 0; i < 4; i++)
    {
        cx += gSpriteVerts[i].x;
        cy += gSpriteVerts[i].y;
    }
    cx *= 0.25f;
    cy *= 0.25f;
    f32 reach = 0.0f;
    for (s32 i = 0; i < 4; i++)
    {
        const f32 dx = gSpriteVerts[i].x - cx;
        const f32 dy = gSpriteVerts[i].y - cy;
        reach = fmaxf(reach, dx * dx + dy * dy);
    }
    const f32 minHalf = window_height > 0 ? window_height * (3.2f / 480.0f) : 3.2f;
    const f32 half = fmaxf(sqrtf(reach) * 2.4f, minHalf);
    const f32 x = pSprite->mXy.x.ToFloat();
    const f32 y = pSprite->mXy.y.ToFloat();
    const f32 z = pSprite->mZpos.ToFloat();
    const f32 fx = Ang16::sine(pSprite->mRotation).ToFloat();
    const f32 fy = Ang16::cosine(pSprite->mRotation).ToFloat();
    const f32 trailLen = TrailLength(pSprite);
    const f32 tailX = x - fx * trailLen;
    const f32 tailY = y - fy * trailLen;
    f32 tailSx, tailSy;
    PortView::GroundToScreen(tailX, tailY, z, &tailSx, &tailSy);
    const f32 vx = tailSx - cx;
    const f32 vy = tailSy - cy;
    const f32 len = sqrtf(vx * vx + vy * vy);
    const u32 colour = 0xFFFF8080u;
    f32 corners[2 * 28];
    const u32 colours[2] = {colour, colour};
    s32 count = 0;
    if (len > 0.001f)
    {
        const f32 px = -vy / len;
        const f32 py = vx / len;
        const f32 tipHalf = half * 0.65f;
        const f32 tailHalf = tipHalf * 0.35f;
        const f32 trailX[4] = {cx - px * tipHalf, cx + px * tipHalf, tailSx + px * tailHalf, tailSx - px * tailHalf};
        const f32 trailY[4] = {cy - py * tipHalf, cy + py * tipHalf, tailSy + py * tailHalf, tailSy - py * tailHalf};
        static const f32 kTrailU[4] = {0.5f, 1.0f, 1.0f, 0.5f};
        static const f32 kTrailV[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        AddQuad(&corners[count * 28], trailX, trailY, kTrailU, kTrailV, tailX, tailY, z);
        count++;
    }
    const f32 coreX[4] = {cx - half, cx + half, cx + half, cx - half};
    const f32 coreY[4] = {cy - half, cy - half, cy + half, cy + half};
    static const f32 kCoreU[4] = {0.0f, 0.5f, 0.5f, 0.0f};
    static const f32 kCoreV[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    AddQuad(&corners[count * 28], coreX, coreY, kCoreU, kCoreV, x, y, z);
    count++;
    port_DrawParticles(3, kAtlasW, kAtlasH, sPixels, 2, corners, colours, count, true);
#else
    (void)pSprite;
#endif
}
} // namespace PortBulletGlow
