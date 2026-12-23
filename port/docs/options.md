# Options

Every setting of reG2's OPTIONS menu (start menu, or Escape in a game), page by page, in the menu's order. The small titles inside a page (SAVES, LIGHTING, SCREEN…) are its groups.

How to read the tables:

- **Original default** is what GTA2 did in 1999 (its registry's defaults, set in GTA2 Manager). "—" means the original had no such setting; "fixed" means it always behaved one way.
- **reG2 default** is the value after the first start's CHOOSE YOUR STYLE: `CLASSIC / ENHANCED` where the two styles differ, a single value where they agree. A style only sets settings still at their default.
- **Key** is the value's name in `gta2_registry.ini`, under `[HKLM\SOFTWARE\DMA Design Ltd\GTA2\Screen]` unless another key is named (`Option`, `Sound`, `Control`). The stored number follows the key where it differs from the menu's text.
- **Needs X**: the setting is greyed, and does nothing, while X is off. Its stored value is kept.
- Performance notes describe what a setting adds per frame. Any per-frame cost grows with FRAME LIMIT (60 frames a second do twice the work of 30) and any per-pixel cost with the resolution: the game draws at the screen's or window's resolution, whatever the game mode.

## GAME

Not in a network game's pause menu.

| Option | Values | Original default | reG2 default | Key | Description |
|---|---|---|---|---|---|
| LANGUAGE | ENGLISH, FRANCAIS, DEUTSCH, ITALIANO, ESPANOL: only those whose `data/<code>.gxt` your copy of the game has; POLSKI, PORTUGUÊS (BR), PORTUGUÊS (PT), NEDERLANDS, РУССКИЙ, УКРАЇНСЬКА, TÜRKÇE: reG2's translations over the English text | set by the installer (the five game languages only) | the system's language if available, else English | `Option/language` (`e`, `f`, `g`, `i`, `s`, `pl`, `pt_BR`, `pt_PT`, `nl`, `ru`, `uk`, `tr`) | The language of the game's texts and of reG2's menus. reG2's translations need the English `data/e.gxt`. Changing it reloads the texts at once, also in a game. No performance cost. |
| TEXT SPEED | VERY FAST, FAST, NORMAL, SLOW, VERY SLOW | NORMAL | NORMAL | `Option/text_speed` (1 to 5) | How long the game's messages stay on screen: their time is this value multiplied by their number of characters. No performance cost. |
| EXPLODING SCORES | ON, OFF | ON | ON | `exploding_on` | Points burst out where they are scored. No performance cost. |
| BLOOD | ON, OFF | — (only the `do_blood` debug setting and the GOREFEST cheat) | ON | `blood` | A pool of blood under the dead. No performance cost. |
| BLOOD EFFECTS | ON, OFF. Needs BLOOD | — | OFF / ON (set by GRAPHICS > PRESET) | `port_blood_effects` | Blood the original design document planned: a car that kills a ped at speed keeps some of the blood where it hit, tyres and feet that cross a pool leave tracks and footprints, and bullets stain the ground. It dries after a while, and a respray or repair washes a car. Performance: no textures or targets of its own, but each blood texel is a tiny quad drawn every frame, so the CPU cost grows with the carnage (thousands of quads at worst). The GPU cost is negligible. |
| CHECK FOR UPDATES | ON, OFF | — | ON | `update_check` | The start menu asks GitHub for a newer release at most once a day and shows it beside the version. Only in builds made with `GTA2_UPDATE_CHECK` (not the Flatpak). No performance cost in a game. |
| **SAVES** | | | | | |
| AUTOSAVE | ON, OFF | — (church saves only) | OFF / ON | `port_autosave` | Saves the city after each job or kill frenzy once the player is safe, and as he leaves the city through the exit arrow. The pause menu's QUIT GAME then offers SAVE AND QUIT. Church saves stay as they were. Performance: a save file written at those moments only. |
| **DIFFICULTY** | | | | | |
| RETRY JOBS | ON, OFF | — | OFF / ON | `port_retry` | A checkpoint is kept as a job or kill frenzy starts. After a failure, the pause menu offers RETRY JOB or RETRY FRENZY. No performance cost. |
| FRENZY RESPAWN | ON, OFF | — (a failed frenzy is gone for good) | OFF / ON | `port_kf_respawn` | A failed kill frenzy comes back on the map, its skull and trigger at once, a vehicle frenzy's vehicle once its spot is clear of cars and out of sight. Off in network games and bonus stages. No performance cost. |
| INFINITE LIVES | ON, OFF | — (only the `do_infinite_lives` debug setting) | OFF | `port_infinite_lives` | Dying costs no life, so there is never a GAME OVER; the player still wakes up at the hospital. Changes nothing in network games. No performance cost. |
| **TIME OF DAY** | | | | | |
| LIGHTING | NOON, DUSK, DAY-NIGHT CYCLE | DUSK (the original had NOON and DUSK) | DUSK / DAY-NIGHT CYCLE | `lighting` (0, 1, 2) | NOON: broad daylight, without lights. DUSK: the original's evening light, street lights on. DAY-NIGHT CYCLE: day, dusk, night and dawn go by as you play. Performance: lights cost only while it is dark, so NOON is the cheapest, most of all with PIXEL LIGHTING, CAR HEADLIGHTS and LIGHT EFFECTS on. The cycle costs as DUSK at night and as NOON at noon. |
| CYCLE LENGTH | 3 to 60 MIN | — | 15 MIN | `day_length` | The real minutes a whole day and night take. Needs DAY-NIGHT CYCLE. No performance cost. |
| START TIME | 0:00 to 23:00 | — | 18:00 | `day_start` | The hour a level starts at. Needs DAY-NIGHT CYCLE. No performance cost. |
| CLOCK | ON, OFF | — | ON | `day_clock` | The cycle's hour on the HUD. Needs DAY-NIGHT CYCLE. No performance cost. |

## GRAPHICS

The DirectX build (without SDL) has only CAR HEADLIGHTS and LIGHT EFFECTS on this page.

Four settings switch every draw from the original's simple shader to a heavier scene shader: PIXEL LIGHTING, SHADOWS SOFT, AMBIENT OCCLUSION and BLOOM. Turning the first of them on costs the most. Each adds its own work on top, listed below.

| Option | Values | Original default | reG2 default | Key | Description |
|---|---|---|---|---|---|
| PRESET | CLASSIC, ENHANCED; CUSTOM when the settings below match neither | CLASSIC (the original's look) | CLASSIC / ENHANCED | `gl_preset` (0, 1) | Sets every setting below at once. It also sets GAME's BLOOD EFFECTS. CLASSIC turns them all off. ENHANCED turns them all on: BLOOM 2, TEXTURE FILTERING ANISOTROPIC and ANTI-ALIASING 4X (OFF on Android and the web, where 4X cost 2 ms a frame on an Adreno 630 phone GPU). From CUSTOM, Left gives CLASSIC and Right ENHANCED. Performance: ENHANCED is by far the heavier. |
| **LIGHTING** | | | | | |
| PIXEL LIGHTING | ON, OFF | OFF (fixed: lights worked out at tile corners) | OFF / ON | `gl_pixel_lighting` | Lights worked out for each pixel instead of at the corners of the tiles, so light pools are round and smooth. Performance: the scene shader. Each lit pixel goes through the lights in its cell of a 32×32 grid (up to 256 lights). The CPU sorts the lights into that grid and uploads them every frame. Costs only while it is dark. Needed by CAR HEADLIGHTS and LIGHT EFFECTS. |
| SHADOWS | ORIGINAL, SOFT | ORIGINAL | ORIGINAL / SOFT | `gl_soft_shadows` (0, 1) | SOFT: the sprites' shadows get soft edges, blurred more for sprites higher above the ground, and overlapping shadows darken once. Performance: one of the heaviest. The scene shader, plus a full-resolution shadow mask that every draw writes, a full-screen pass each frame, and a blur of 9 to 81 texture reads for each shadow pixel. |
| AMBIENT OCCLUSION | ON, OFF | — | OFF / ON | `gl_ambient_occlusion` | Soft shade in inner corners and at the foot of walls, worked out from the map's blocks, in every LIGHTING. Performance: the scene shader, and up to 3 reads of 3D textures per pixel. Those textures take about 23 MB of GPU memory and are baked again on the GPU when a script changes blocks. The CPU checks 2 rows of the map each frame (the whole map in about 2 seconds). |
| FIRE EFFECTS | ON, OFF | — | OFF / ON | `gl_fire_effects` | Heat haze over flames, a plume of smoke drawn from the game's own smoke frames and lit by the fires, and a few embers, over burning cars, wrecks and fires. Performance: only while fire is on screen. Heat haze draws the flames again into a quarter-resolution mask, copies the fire's area of the frame, and distorts that area only. Smoke is simulated on the CPU (up to 256 puffs and 64 embers) and its see-through puffs add overdraw. |
| GUN EFFECTS | ON, OFF | — | OFF / ON | `port_gun_effects` | Two effects the original design document planned: guns throw out spent casings, a few brass pixels, and a machine gun smokes after about 30 shots in a row. Performance: negligible (a few small quads, a little CPU). |
| CAR HEADLIGHTS | ON, OFF. Needs PIXEL LIGHTING | — | OFF / ON | `car_headlights` | Headlight beams and brake lights on cars after dark. Performance: 4 beams per car near the view, and beams are the most expensive kind of light per pixel. Only while it is dark. |
| LIGHT EFFECTS | ON, OFF. Needs PIXEL LIGHTING | — | OFF / ON | `light_effects` | Light from fires, explosions, gunfire, the flamethrower, electric guns, rockets and burning peds. Performance: more lights for each pixel to go through during fights. Only while it is dark. |
| BLOOM | OFF, 1 to 5 | — | OFF / 2 | `gl_bloom` (0 to 5) | A glow around fires, explosions and lights. The number is its strength. Performance: the same at any strength. The scene shader, an extra full-resolution target that every draw writes, then 3 blur passes at a quarter of the resolution and a full-resolution pass to add the glow, each frame. |
| **IMAGE** | | | | | |
| TRUE COLOUR | ON, OFF | OFF (fixed: 16-bit colour) | OFF / ON | `gl_true_colour` | Full colours instead of the original's 16-bit textures and screen, so gradients lose their bands. Performance: the frame doubles from 16 to 32 bits per pixel, so more memory bandwidth. Textures are stored in 32 bits either way. Changing it uploads every texture again once. |
| TEXTURE FILTERING | BILINEAR (ORIGINAL), ANISOTROPIC, PIXELATED, SHARP BILINEAR | BILINEAR | BILINEAR / ANISOTROPIC | `gl_texture_filter` (0, 2, 3, 4) | BILINEAR: the original's smooth textures. ANISOTROPIC: textures with mipmaps and anisotropic filtering, which stops them shimmering when the camera is high. PIXELATED: the game's textures drawn as sharp squares of texels; the menus stay smooth. SHARP BILINEAR: the same squares with their edges blended over one screen pixel, so they keep an even size as the camera moves. Performance: PIXELATED is the cheapest. ANISOTROPIC builds the mipmaps on the CPU each time a texture is uploaded, so new textures load more slowly and take a third more memory. SHARP BILINEAR adds a little math per pixel. |
| ANTI-ALIASING | OFF, 2X, 4X, 8X: up to what the GPU can do | OFF | OFF / 4X (OFF on Android and the web) | `gl_msaa` (0, 2, 4, 8) | Multisample anti-aliasing: smoother edges. Performance: each pixel's colour is kept 2, 4 or 8 times, then resolved once per frame. 4X cost 2 ms a frame on an Adreno 630. Phone GPUs that resolve in their tile memory need no extra memory for it. |

## DISPLAY

Android: no FULL SCREEN or DISPLAY MODE (always full screen at the display's mode), and a TOUCH SCREEN group. The web: no FULL SCREEN, DISPLAY MODE or VSYNC (the page owns them). The DirectX build: no DISPLAY MODE, ASPECT RATIO, VSYNC or MINIMAP settings.

| Option | Values | Original default | reG2 default | Key | Description |
|---|---|---|---|---|---|
| **SCREEN** | | | | | |
| FULL SCREEN | ON, OFF | ON | ON | `start_mode` (1 full screen, 0 a window) | Full screen or a window, as Alt+Enter. Performance: in a window, the game draws at the window's size. |
| DISPLAY MODE | DESKTOP, or one of the screen's modes (resolution and refresh rate) | 640×480 | DESKTOP | `port_fullscreen_width`, `port_fullscreen_height`, `port_fullscreen_centihz` | Full screen at the desktop's resolution (borderless), or in one of the screen's own modes. Performance: the game draws at this resolution, so a lower mode lowers every per-pixel cost (shaders, BLOOM, SHADOWS, ANTI-ALIASING). |
| ASPECT RATIO | AUTO, 4:3, 16:10, 16:9, 21:9 | 4:3 (fixed) | AUTO | `port_aspect_ratio` (0 to 4) | AUTO follows the screen's shape, up to 32:9: a wider screen shows more of the city on the sides. The others keep their shape, with black bars. Performance: a wider view has more of the city to draw. |
| VSYNC | ON, OFF | — | ON | `port_vsync` | Frames paced by the screen's refresh: each frame stays on screen equally long, without tearing. Adaptive where the driver has it. OFF: a timer paces the frames. Performance: none; above 30, a new frame comes every whole number of refreshes nearest the FRAME LIMIT. |
| FRAME LIMIT | 30 ORIGINAL, 60, 120, 144, 240, UNLIMITED | 30 (one frame per game step) | 60 / UNLIMITED | `port_max_fps` (0 unlimited) | The game always runs at its original 30.3 steps a second. 30 ORIGINAL draws one frame after each step, as the original. Higher values draw frames in between, with sprites and camera interpolated, which shows the game one step (33 ms) late. UNLIMITED with VSYNC draws a frame each refresh. Performance: the biggest lever. Every frame draws the whole scene again, so 60 doubles the GPU and drawing work of 30, and 120 quadruples it. The game logic costs the same at any value. |
| SHOW FPS | ON, OFF | — | OFF | `port_show_fps` | The frames drawn per second, in a corner of the HUD. No performance cost. |
| **VIEW** | | | | | |
| BRIGHTNESS | 1 to 20 | 10 | 10 | `gamma` | The screen's gamma. No performance cost. |
| CAMERA ZOOM | −5 to 5 | 0 (fixed) | 0 | `camera_zoom` | Each step above 0 brings the camera closer by 9/8; below 0 sees further. A network game uses the server's. Performance: zoomed out, more of the city is on screen to draw. |
| CAR ZOOM | −5 to 5 | — | 0 | `port_car_zoom` | In a car, CAMERA ZOOM plus these steps: below 0 sees further. Not in network games or replays. Performance: as CAMERA ZOOM. |
| CAR CAMERA | ORIGINAL, CENTRED, LOCKED | ORIGINAL (fixed) | ORIGINAL | `port_car_camera` (0 to 2) | ORIGINAL: the view looks ahead of the car and rises with speed. CENTRED: the car stays at the centre, the view still rises with speed. LOCKED: the car at the centre, the view at one height. Not in network games or replays. No performance cost. |
| **HUD** | | | | | |
| HUD SCALE | 50 to 150, by 10 | 100 (fixed) | 100; on a screen under 600 dp high (a phone's), larger by what it lacks, up to 150 | `hud_scale` | The HUD's size in percent. No performance cost. |
| SAFE AREA | 0 to 10 | 0 (fixed) | 0 | `hud_margin` | The HUD's distance from the screen's edges, in percent of its width or height: for TVs that crop the picture, or a phone's notch. No performance cost. |
| MINIMAP | ON, OFF | — | OFF | `port_minimap` | A small map of the streets around the player in the bottom left corner, with the gangs' icons, the job's targets, the places found, and the gangs and police out to get him. It zooms out as the camera rises. Not in network games. Performance: small. Its map (1024×1024, 4 MB) is built on the CPU as a level loads; each frame draws one mesh in a small corner. |
| MINIMAP STYLE | SCANNER, RADAR | — | SCANNER | `port_minimap_skin` (0, 1) | SCANNER: a police scanner in the HUD's style. RADAR: a plain round radar, as in GTA3. Needs MINIMAP. No performance cost. |
| MINIMAP ONLY | ON, OFF | — | OFF | `port_minimap_only` | Hides the game's arrows around the player: phones and targets show on the minimap only. Needs MINIMAP. No performance cost. |
| **TOUCH SCREEN** (Android) | | | | | |
| TOUCH CONTROLS | AUTO, ON, OFF | — | AUTO | `touch_controls` (0 to 2) | AUTO: shown while you play by touch, hidden while a gamepad or keyboard is used. No performance cost. |
| SIZE | 50 to 200, by 10 | — | 100 | `touch_size` | The touch controls' size, in percent. No performance cost. |
| OPACITY | 10 to 100, by 10 | — | 60 | `touch_opacity` | How solid the touch controls are drawn, in percent. No performance cost. |

## SOUND

| Option | Values | Original default | reG2 default | Key | Description |
|---|---|---|---|---|---|
| SOUND EFFECTS | 0 to 10 | 10 | 10 | `Sound/SFXVol` (0 to 127) | The sound effects' volume. No performance cost. |
| MUSIC | 0 to 10 | 10 | 10 | `Sound/CDVol` (0 to 127) | The radio's and the menus' music volume. No performance cost. |
| 3D SOUND | ON, OFF | OFF | OFF | `Sound/do_3d_sound` (on while the value exists) | Sounds placed around you, with the echo of the place: positional sound through [OpenAL Soft](https://github.com/kcat/openal-soft), the game's EAX environments as reverb. Needs the OpenAL Soft library next to the game, else it stays OFF. `GTA2_HRTF=1` renders it for headphones. Not on Android or the web. Performance: some CPU for the positional mix and the reverb, more with `GTA2_HRTF`. |

## CONTROLS

The settings, after the bindings on the page. Not in the DirectX build.

| Option | Values | Original default | reG2 default | Key | Description |
|---|---|---|---|---|---|
| CONTROLS | CLASSIC, TWIN STICK | CLASSIC (fixed: the original's tank controls) | CLASSIC / TWIN STICK | `port_controls` (0, 1) | On foot. CLASSIC: the original's tank controls, which turn and move the player. TWIN STICK: move with one stick or WASD, aim with the other or the mouse; shots go where you aim. The turrets of the fire truck, tank and gun jeep aim the same way. Not in network games. No performance cost. |
| AIM CAMERA | ON, OFF. Needs TWIN STICK | — | ON | `port_aim_camera` | ON: the view leads a little ahead toward the aim, and Shift, LT or R3 held looks further. OFF: the view stays on the player. No performance cost. |
| STRAFE ANIMATION | ON, OFF. Needs TWIN STICK | — | ON | `port_strafe_animation` | Experimental. ON: the legs follow your move, not your aim. OFF: the original's run, the legs facing the aim. No performance cost. |
| CROSSHAIR | ON, OFF. Needs TWIN STICK | — | ON | `port_crosshair` | ON: a ring shows where you aim. OFF: no ring; the player faces where you aim. No performance cost. |
| VIBRATION | ON, OFF | — | ON | `port_vibration` | The gamepad shakes when you are hit, in explosions and in crashes. No performance cost. |

### Bindings

Each control has three columns: KEYBOARD (the original's keys), ALTERNATE (a second key, mouse button or wheel notch) and GAMEPAD. Select a cell, press Enter, then the new input: Escape cancels (Back on the gamepad column), Delete clears an alternate or gamepad input. DEFAULT KEYS puts back the defaults below. The keys are stored as DirectInput scan codes in `[HKLM\SOFTWARE\DMA Design Ltd\GTA2\Control]`: `<n>` for the keyboard, `alt_<n>` for the alternate, `pad_<n>` for the gamepad, `<n>` the control's number. The alternate keys go by their position on the keyboard, so WASD stays WASD on an AZERTY keyboard. The gamepad shows PlayStation symbols on a PlayStation pad.

| Control | Original default | KEYBOARD | ALTERNATE | GAMEPAD | Description |
|---|---|---|---|---|---|
| FORWARD | Up | Up | W | left stick or d-pad up | Walk forward, or accelerate. |
| BACKWARD | Down | Down | S | left stick or d-pad down | Walk backward, or brake and reverse. |
| LEFT | Left | Left | A | left stick or d-pad left | Turn left (with TWIN STICK, walk left). |
| RIGHT | Right | Right | D | left stick or d-pad right | Turn right (with TWIN STICK, walk right). |
| ATTACK | Left Ctrl | Left Ctrl | left mouse button | A (RT with TWIN STICK on foot) | Shoot or punch. |
| ENTER OR EXIT | Enter | Enter | F | Y | Get in or out of a vehicle. |
| JUMP OR BRAKE | Space | Space | none | B | Jump on foot, handbrake in a vehicle. |
| PREVIOUS WEAPON | Z | Z | wheel up | LB | |
| NEXT WEAPON | X | X | wheel down | RB | |
| HORN OR TAUNT | Tab | C | E | X | The horn in a vehicle, a taunt on foot. |
| LOOK AROUND | Left Alt | Left Alt | none | LT | |
| PREVIOUS STATION | — | F1 | none | none | In a car with a radio: the previous station, as the pause menu's RADIO. Not in network games, where F1 is READY. |
| NEXT STATION | — | F2 | none | none | The next station. |
| SCORES | — | Tab | none | Back (fixed) | Held: a network game's scoreboard. |

The original's twelfth control, SPECIAL 3 (Right Shift, RT), does nothing in the game: it keeps its binding but is not shown.
