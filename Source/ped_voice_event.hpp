#pragma once

// Ped::mVoiceEvent, played by sound_obj::HandlePedVoiceEvent
namespace ped_voice_event
{
enum
{
    angry_robbed_driver_13 = 13, // a robbed driver turned angry_armed_robbed_driver_12
    very_angry_robbed_driver_14 = 14, // a robbed driver turned very_angry_armed_robbed_driver_13
    elvis_bumped_22 = 22, // an Elvis the player walks into
    elvis_ambient_23 = 23, // Elvis peds, on the shared gElvisVoiceTimer
#if defined(GTA2_PORT)
    port_taunt_reaction_40 = 40, // Port: TAUNT REACTIONS, a ped answers the player's burp or fart (port/src/taunt_reactions.hpp)
#endif
};
} // namespace ped_voice_event
