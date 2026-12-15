#include "touch_look.hpp"
#include "Camera.hpp"
#include "Game.hpp"
#include "Ped.hpp"
#include "Player.hpp"
#include "saves.hpp"
#include "settings.hpp"
#include "touch_controls.hpp"
#include "view.hpp"
#include "winmain.hpp"
#include <math.h>

namespace PortTouchLook
{
namespace
{
// The player kept this part of the half screen from its edges.
const f32 kEdge = 0.1f;
// Let go: this part of the way back each step, 30 a second (91% of it in half a second).
const f32 kReturn = 0.15f;

bool sDown;
int sId;
// The finger's place at the last step, in the game's screen pixels.
f32 sLastX;
f32 sLastY;
// The view's move on the ground.
f32 sOffX;
f32 sOffY;

f32 ToF(Fix16 v)
{
    return v.mValue / 16384.0f;
}

f32 Clamp(f32 v, f32 lo, f32 hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
} // namespace

void Apply(Camera* pCamera, Ped* pPed, Fix16& x, Fix16& y)
{
    Player* pPlayer = gGame_0x40 ? gGame_0x40->mLocalPlayer : NULL;
    if (!pPlayer || pCamera != &pPlayer->mGameCamera || !gViewCamera || !pPed)
    {
        return;
    }
    // Off, no finger drags the view. A replay's or a network game's view stays the game's own: where traffic appears
    // depends on it.
    if (!PortSettings::TouchLook() || PortSaves::Replaying() || bStartNetworkGame)
    {
        sDown = false;
        sOffX = sOffY = 0.0f;
        return;
    }
    f32 fx = 0.0f;
    f32 fy = 0.0f;
    int id = 0;
    const bool down = PortTouch::LookFinger(&fx, &fy, &id);
    fx *= static_cast<f32>(gViewCamera->mScreenPxWidth);
    fy *= static_cast<f32>(gViewCamera->mScreenPxHeight);
    // The ground a screen pixel covers at the player's height, in the drawn view (PortView's projection is linear).
    const f32 z = ToF(pPed->get_cam_z());
    f32 x0, y0, x1, y1;
    PortView::ScreenToGround(0.0f, 0.0f, z, &x0, &y0);
    PortView::ScreenToGround(1.0f, 1.0f, z, &x1, &y1);
    const f32 perPxX = x1 - x0;
    const f32 perPxY = y1 - y0;
    if (down && sDown && id == sId)
    {
        // The ground follows the finger: the view goes the other way.
        sOffX -= (fx - sLastX) * perPxX;
        sOffY -= (fy - sLastY) * perPxY;
    }
    else if (!down)
    {
        sOffX -= sOffX * kReturn;
        sOffY -= sOffY * kReturn;
        if (sOffX * sOffX + sOffY * sOffY < 1e-4f)
        {
            sOffX = sOffY = 0.0f;
        }
    }
    // A finger put down, or another one in place of the first, only takes its place: no jump.
    sDown = down;
    sId = id;
    sLastX = fx;
    sLastY = fy;
    // The player on the screen once the view gets to its target: where he is from it, the other leads (the car's speed,
    // AIM CAMERA) in it. The move never takes him further out than they do, and none is always allowed.
    const f32 halfX = static_cast<f32>(gViewCamera->mScreenPxCenterX) * perPxX * (1.0f - kEdge);
    const f32 halfY = static_cast<f32>(gViewCamera->mScreenPxCenterY) * perPxY * (1.0f - kEdge);
    const f32 relX = ToF(pPed->get_cam_x()) - ToF(x);
    const f32 relY = ToF(pPed->get_cam_y()) - ToF(y);
    sOffX = Clamp(sOffX, fminf(0.0f, relX - halfX), fmaxf(0.0f, relX + halfX));
    sOffY = Clamp(sOffY, fminf(0.0f, relY - halfY), fmaxf(0.0f, relY + halfY));
    if (sOffX || sOffY)
    {
        x += Fix16(sOffX);
        y += Fix16(sOffY);
    }
}
} // namespace PortTouchLook
