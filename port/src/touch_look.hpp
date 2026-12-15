// DISPLAY's TOUCH LOOK (Android): a finger dragged on the screen where no touch control is moves the view, as a map under
// it: the ground under the finger follows it, so what is beyond comes into view. Let go, the view comes back to where it
// was, as the original's LOOK AROUND (Camera::HandlePanning) does. The player stays on the screen, a tenth of its half
// from its edges, as with the original's pan (300 and 220 of a 320 by 240 half screen) and AIM CAMERA's LOOK FURTHER:
// traffic and pedestrians appear around the view, so a view further off would move them away from the player. On foot
// and in a vehicle, on top of the car's lead and AIM CAMERA's. The finger is the touch controls' (touch_controls.hpp):
// on the right half, off their buttons, on foot (the left half is the stick's; with TWIN STICK the right half is the
// aim's) and in a vehicle, or anywhere while they are hidden.
#pragma once

#include "fix16.hpp"

class Camera;
class Ped;

namespace PortTouchLook
{
// From Camera::UpdateFollowPedCamera, the view's target (x, y) for pPed with every other lead in it: moved by the drag.
void Apply(Camera* pCamera, Ped* pPed, Fix16& x, Fix16& y);
} // namespace PortTouchLook
