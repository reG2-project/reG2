// LIGHTING's DAY-NIGHT CYCLE: the hour from the level's ticks, the NOON look by day and the level's own
// (DUSK) ambient by night, the lights fading in at dusk and out at dawn, and a slight tint.
#pragma once

#include "types.hpp"

namespace PortDayNight
{
// A level starts: at the hour its save was written, START TIME without one or from a save written before it.
void Start(const char_type* pSaveName);
// START TIME changed: the level goes on from it.
void ForgetSavedHour();
// CYCLE LENGTH is about to change: the level goes on from the hour it has, at the new pace.
void KeepHour();
// The time of day in minutes from midnight, as saved.
u16 Minute();

// In place of gbh_SetAmbient for the level's ambient, before anything of the frame is drawn.
void SetAmbient(f32 ambient);

// CLOCK: the hour on the HUD, by the money.
void DrawClock();

// How much of their light the level's lights give this frame: 0 at NOON, 1 with LIGHTING, 0 to 1 in the cycle.
f32 LightsShare();

// gLighting, but false by day in the cycle: cars keep their lights in their sprite, as at NOON.
bool Lit();
} // namespace PortDayNight
