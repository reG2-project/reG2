#pragma once

#include "types.hpp"

class Sprite;

namespace PortBulletGlow
{
const f32 kTrailLength = 1.2f;

bool IsTracerModel(s32 model);
f32 TrailLength(const Sprite* pSprite);
void Draw(const Sprite* pSprite);
void Reset();
}
