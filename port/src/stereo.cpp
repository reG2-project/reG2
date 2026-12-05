#include "stereo.hpp"
#include "settings.hpp"
#include "view.hpp"
#include "Camera.hpp"
#include "Car.hpp"
#include "Game.hpp"
#include "Ped.hpp"
#include "Player.hpp"

// compat/src/video_port.cpp
void port_StereoBeginEye();
void port_StereoSaveEye(s32 eye);
void port_SetStereoOptions(f32 convergenceFraction, bool swapEyes);

namespace PortStereo
{
namespace
{
// The eyes' separation at STEREO STRENGTH 100%, in blocks.
const f32 kSeparation = 0.065f;

// The depth (the camera's height over it, plus the game's 8) at which the eyes' images align.
Fix16 ConvergenceDepth(const Player* pPlayer, const Camera& camera)
{
    Fix16 depth(PortSettings::StereoZeroDistance());
    Ped* pPed = pPlayer->mPlayerPed;
    if (PortSettings::StereoZeroToPlayer() && pPed)
    {
        Car* pCar = pPed->get_car();
        depth = camera.mCurPos.mZ + Fix16(8) - (pCar ? pCar->GetZ() : pPed->get_cam_z());
    }
    return depth < Fix16(0.25f) ? Fix16(0.25f) : depth;
}

void DrawEye(Camera& camera, Fix16 x)
{
    camera.mCurPos.mX = x;
    camera.UpdateBoundaries();
    PortView::BeginDraw();
    gGame_0x40->Draw();
}
} // namespace

bool Draw()
{
    Player* pPlayer = gGame_0x40 ? gGame_0x40->mDrawPlayer : NULL;
    if (PortSettings::StereoMode() == 0 || !pPlayer)
    {
        return false;
    }
    Camera& camera = pPlayer->mViewCamera;
    const Fix16 x = camera.mCurPos.mX;
    const f32 separation = kSeparation * PortSettings::StereoStrength() / 100.0f;
    const Fix16 half(separation * 0.5f);

    // Each eye's camera moves its images the other way, by separation * scale / depth screen pixels between them: the
    // presentation shifts them back by that at the convergence depth (GLRenderer::PresentStereo).
    const s32 width = camera.mScreenPxWidth > 0 ? camera.mScreenPxWidth : 640;
    const f32 convergence = separation * camera.mScreenScale.x.ToFloat() / ConvergenceDepth(pPlayer, camera).ToFloat() / width;
    port_SetStereoOptions(convergence, PortSettings::StereoSwapEyes());

    port_StereoBeginEye();
    DrawEye(camera, x - half);
    port_StereoSaveEye(0);
    port_StereoBeginEye();
    DrawEye(camera, x + half);

    camera.mCurPos.mX = x;
    camera.UpdateBoundaries();
    PortView::BeginDraw();
    return true;
}
} // namespace PortStereo
