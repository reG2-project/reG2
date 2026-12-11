// TAUNT REACTIONS: the peds around the player answer his burp or fart (HORN OR TAUNT on foot, the original's voice event
// 20). A moment after it, the nearest ones say something: the law its own lines, the others the shouts the game gives
// angry drivers. An ordinary ped on the pavement who has to put up with it three times in a short while moves away from
// him, running off as from a punch. The law, gang members, peds that are after him or busy with something else, mission peds and
// his own followers only say something: what they were doing goes on.
// Single player only, as TWIN STICK: a network game's server and a recording play the original's.
#pragma once

#include "types.hpp"

class Ped;

namespace PortTauntReactions
{
// Every step the player walks (Player::DoPedControlInputs), after the original's controls: taunted is true on the step
// he burped or farted.
void PedControls(Ped* pPlayerPed, bool taunted);

// The sample a ped says for ped_voice_event::port_taunt_reaction_40 (sound_obj::HandlePedVoiceEvent): random is a number
// of the sound's random table, law the original's choice of the louder voice there (the law, the tanks).
s32 Sample(bool law, u32 random);
} // namespace PortTauntReactions
