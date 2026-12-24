#include "game_effects.hpp"
#include "blood_effects.hpp"
#include "bullet_glow.hpp"
#include "fire_smoke.hpp"
#include "gun_fx.hpp"
#include "heat_haze.hpp"
#include "lights.hpp"
#include "shot_flash.hpp"

namespace PortEffects
{
void EndGame()
{
    PortGunFx::Reset();
    PortBulletGlow::Reset();
    PortShotFlash::Clear();
    PortFireSmoke::Reset();
    PortHeatHaze::Reset();
    PortLights::Reset();
    PortBloodEffects::Reset();
}
} // namespace PortEffects
