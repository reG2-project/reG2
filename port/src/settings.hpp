// The settings both option menus show (frontend pages and in-game pause menu): their names, the
// text of their values, and changing them (stored in the registry, applied at once where possible).
#pragma once

#include "types.hpp"
#include <stddef.h>

namespace PortSettings
{
enum Id
{
    kSfxVolume,
    kMusicVolume,
    k3dSound,
    kTextSpeed,
    kLanguage,
    kFullScreen,
    kBrightness,
    kLighting,
    kExplodingScores,
    kFrameLimit,
    kTrueColour,
    kBloom,
    kPerPixelLighting,
    kHeadlights,
    kVsync,
    kDisplayMode,
    kZoom,
    kHudScale,
    kSafeArea,
    kLightEffects,
    kTextureFilter,
    kAntiAliasing,
    kShadows,
    kPreset,
    kDayLength,
    kStartTime,
    kClock,
    kControls,
    kAimCamera,
    kStrafeAnimation,
    kVibration,
    kBlood,
    kUpdateCheck,
    kShowFps,
    kAutosave,
    kRetry,
    kKfRespawn,
    kInfiniteLives,
    kAmbientOcclusion,
    kFireEffects,
    kCrosshair,
    kMinimap,
    kMinimapOnly,
    kMinimapSkin,
    kCarCamera,
    kCarZoom,
    kTouchControls,
    kTouchSize,
    kTouchOpacity,
    // TOUCH LOOK (Android): a finger dragged where no touch control is moves the view (touch_look.hpp).
    kTouchLook,
    kAspectRatio,
    kGunEffects,
    kBloodEffects,
    // DISPLAY's PAUSE MENU: over the game with the map, PROGRESS and tabs (pause_modern.cpp), or the list of before.
    kPauseMenu,
    // CHEATS (cheats.hpp), for a single player game but a replay: GOD MODE, ALL WEAPONS, and the original's cheat codes
    // (Frontend::HandleCheatCode) as settings.
    kGodMode,
    kAllWeapons,
    kKeepWeapons,
    kEndlessAmmo,
    kDoubleDamage,
    kInvisibility,
    kJailCard,
    kFreeShopping,
    kOpenCities,
    kOnlyElvis,
    kMuggers,
    kNakedPeds,
    kMiniCars,
    // CHEATS' WHOLE MAP: the MAP and the minimap as if the player had been everywhere (explored.hpp).
    kWholeMap,
    // CHEATS' KILL FRENZIES: their time and how many they ask for (ScriptThread.cpp: START_BASIC_KF).
    kFrenzyTime,
    kFrenzyTargets,
    // MONEY AND RESPECT: the player's in game, changed at once.
    kMoney,
    kLives,
    kMultiplier,
    kWanted,
    kRespect1,
    kRespect2,
    kRespect3,
    // SOUND's SUBTITLES, the job briefs at the bottom of the screen (subtitles.hpp): the colour of their text and of their
    // highlighted words, of the font's own and its remaps; a shadow or an outline; a dark box behind them.
    kSubtitleColour,
    kHighlightColour,
    kSubtitleOutline,
    kSubtitleBox,
    // SUBTITLES' KEY WORDS ONLY: HIGHLIGHT COLOUR for a brief's key words only, also where the original highlights the
    // whole brief but them.
    kSubtitleKeyWords,
    // GAME's PEDESTRIANS and TRAFFIC: how many times the original's walk and drive about for as much of the streets
    kPedDensity,
    kTrafficDensity,
    kCount,
    // Group titles in the pages' lists: the settings after one, up to the next, are under it.
    kSavesGroup,
    kDifficultyGroup,
    kTimeOfDayGroup,
    kLightingGroup,
    kImageGroup,
    kScreenGroup,
    kViewGroup,
    kHudGroup,
    kTouchGroup,
    kPlayerGroup,
    kStreetsGroup,
    kFrenziesGroup,
    kRespectGroup,
    kSubtitlesGroup,
    kGroupsEnd,
};

// The settings of each options page, in their order, with their group titles.
extern const Id kGameSettings[];
extern const s32 kNumGameSettings;
extern const Id kGraphicsSettings[];
extern const s32 kNumGraphicsSettings;
extern const Id kDisplaySettings[];
extern const s32 kNumDisplaySettings;
extern const Id kSoundSettings[];
extern const s32 kNumSoundSettings;
extern const Id kCheatsSettings[];
extern const s32 kNumCheatsSettings;
extern const Id kMoneySettings[];
extern const s32 kNumMoneySettings;

// The page lists it: OPEN ALL CITIES only out of a game, MONEY AND RESPECT's only in a single player game but a replay, a
// gang's RESPECT for the level's gangs.
bool Shown(Id id);
// A gang's RESPECT is named after the gang, as the game's job briefs write it: false for the others.
bool GangName(Id id, wchar_t* pOut, s32 size);

// The port's menu texts in the language of the loaded text table, from their English text.
const wchar_t* Translate(const wchar_t* pEnglish);
// The same for a text formatting the number n: its plural form for n where the translation has them.
const wchar_t* TranslatePlural(const wchar_t* pEnglish, s32 n);
// A translated text's length at most (plural forms together); longer ones are cut.
const size_t kMaxText = 200;
// swprintf into pOut, cut to its size.
void Format(wchar_t* pOut, size_t size, const wchar_t* pFormat, ...);

// data\<code>.gxt is there: the 2004 freeware has only English and Spanish.
bool LanguageInstalled(char code);

bool IsGroup(Id id);
// In English, as the key to Translate; a group's title.
const wchar_t* Name(Id id);
// pOut holds kValueLength characters.
const size_t kValueLength = 96;
void Value(Id id, wchar_t* pOut);
// The numeric settings, shown as sliders: false for the others.
bool Range(Id id, s32* pMin, s32* pMax, s32* pValue);
// The setting another one only works with, kCount if none.
Id Requirement(Id id);
// False while the setting's requirement is off: the menu shows it greyed and doesn't change it, and its
// stored value is kept.
bool Enabled(Id id);
// Changing the language reloads the text table and lays the frontend's or the HUD's texts out again.
void Change(Id id, s32 delta);

// Car headlight beams, and the other added lights (lights.hpp), with the dusk and pixel lighting.
bool Headlights();
bool LightEffects();
// AMBIENT OCCLUSION (ambient_occlusion.hpp).
bool AmbientOcclusion();
// FIRE EFFECTS: HEAT HAZE (heat_haze.hpp), smoke and embers (fire_smoke.hpp).
bool FireEffects();
// GUN EFFECTS: gun smoke after long bursts and spent casings (gun_fx.hpp).
bool GunEffects();
// BLOOD EFFECTS: blood on cars, bloody tyre tracks and footprints, bullet stains (blood_effects.hpp).
bool BloodEffects();

// LIGHTING's DAY-NIGHT CYCLE (day_night.hpp), its CYCLE LENGTH in minutes and its START TIME, the hour a
// level starts at.
bool DayNightCycle();
s32 DayLength();
s32 StartTime();
// CLOCK: the cycle's hour on the HUD.
bool Clock();

// HUD SCALE: 1 for the original's size.
f32 HudScale();

// MINIMAP: a map of the streets around the player in a corner of the HUD (minimap.hpp).
bool Minimap();
// MINIMAP ONLY: with MINIMAP, the game's arrows round the player hidden, phones and targets on the minimap alone.
bool MinimapOnly();
// MINIMAP ONLY: 0 OFF, 1 ON (MinimapOnly), 2 TARGET ONLY (the gangs' phones' arrows hidden, the job's and JOBS' shown).
s32 MinimapArrows();
// MINIMAP STYLE: the minimap's skin, an index of PortMinimap's kSkins (0 the police scanner, 1 the round radar).
s32 MinimapSkin();
// PAUSE MENU on MODERN: the pause menu over the game with the map, PROGRESS and tabs (pause_modern.cpp).
bool ModernPauseMenu();
// SUBTITLES: TEXT COLOUR and HIGHLIGHT COLOUR, twice the font's 10 colours (its own, then its remaps 0 to 8), each as it is
// and then bright: colour / 2 the font's, colour % 2 bright; OUTLINE 0 none, 1 a shadow, 2 an outline; BACKGROUND.
const s32 kNumSubtitleColours = 20;
s32 SubtitleColour();
s32 HighlightColour();
s32 SubtitleOutline();
bool SubtitleBox();
bool SubtitleKeyWords();
// PEDESTRIANS and TRAFFIC, how many times the original's walk and drive about for as much of the streets (net_hooks.hpp:
// PortPedScale, PortTrafficLimit), in quarters: kMinDensity X1 (the original's) to kMaxDensity X2. Not in a network game
// or a replay.
const s32 kMinDensity = 4;
const s32 kMaxDensity = 8;
s32 PedDensity();
s32 TrafficDensity();

// CONTROLS: TWIN STICK moves and aims apart on foot (twin_stick.hpp).
bool TwinStick();
// AIM CAMERA: with TWIN STICK, the view leads along the aim.
bool AimCamera();
// STRAFE ANIMATION: with TWIN STICK, the legs follow the walk rather than the aim.
bool StrafeAnimation();
bool Crosshair();
// VIBRATION: the gamepad shakes as the player is hit, in explosions and in crashes (rumble.hpp).
bool Vibration();

// CHECK FOR UPDATES: the start menu shows a newer release (options_menu.hpp).
bool UpdateCheck();

// SHOW FPS: the frames drawn per second in a corner of the HUD (frame_loop.hpp).
bool ShowFps();

// AUTOSAVE: a save after each job and on quitting, beside the church's (autosave.hpp).
bool Autosave();

// RETRY JOBS: a checkpoint before each job and kill frenzy, to go back to after a failure (retry.hpp).
bool Retry();

// FRENZY RESPAWN: a failed kill frenzy comes back on the map (retry.hpp).
bool KfRespawn();

// INFINITE LIVES: dying costs no life, so no GAME OVER, through the game's do_infinite_lives debug flag.
bool InfiniteLives();

// CHEATS (cheats.hpp). GOD MODE: nothing hurts the player. ALL WEAPONS: every weapon, its ammo kept full.
bool GodMode();
bool AllWeapons();
// The original's cheats (Frontend::HandleCheatCode): KEEP WEAPONS ARSESTAR, ENDLESS AMMO VOLTFEST and FLAMEON (1 the
// electrogun, 2 the flamethrower, 3 both), DOUBLE DAMAGE SCHURULZ, INVISIBILITY HUNSRUS, NO LOSS IF BUSTED the unlimited jail
// card, FREE CAR SHOPS EATSOUP, ONLY ELVISES LASVEGAS, MUGGERS EVERYWHERE BUCKFAST, NAKED PEDS NEKKID, MINI CARS FISHFLAP.
bool KeepWeapons();
s32 EndlessAmmo();
bool DoubleDamage();
bool Invisibility();
bool JailCard();
bool FreeShopping();
bool OnlyElvis();
bool Muggers();
bool NakedPeds();
bool MiniCars();
// WHOLE MAP: every place explored on both maps while it is on; the explored kept as they are, saved as they are.
bool WholeMap();
// FRENZY TIME and FRENZY TARGETS: a kill frenzy's time, in percent of the script's (100, 150, 200, 300), and how many it
// asks for (100, 75, 50, 25), its timer and counter with them (ScriptThread.cpp: START_BASIC_KF). 100 in a network game
// or a replay.
s32 FrenzyTimePercent();
s32 FrenzyTargetPercent();
// The flag from the setting or the registry's debug setting, from the latter alone for an attract demo.
void ApplyInfiniteLives(bool demo);

// What the setting does, or its value where that is not plain, on two lines at most under the page; NULL if
// nothing. A setting with help has it for every value.
const wchar_t* Help(Id id);

// TOUCH CONTROLS (touch_controls.hpp): 0 AUTO, shown while the touch screen is the input in use, 1 ON, 2 OFF; their
// SIZE (1 the usual) and OPACITY (0 to 1).
s32 TouchControls();
f32 TouchSize();
f32 TouchOpacity();
// TOUCH LOOK: a finger dragged on the screen where no touch control is moves the view, the player kept on it.
bool TouchLook();

// SAFE AREA: the part of the screen's width or height kept clear at each edge, 0 to 0.1.
f32 SafeArea();

// FRAME LIMIT: frames drawn per second, 30 the original's pacing, 0 no limit.
s32 MaxFps();

// The renderer's options from the registry, at start-up.
void ApplyRenderOptions();

// The first start's styles (welcome.hpp), both drawing a frame per screen refresh. CLASSIC: its preset, original
// lighting and controls, church saves only; ENHANCED: its preset, day-night cycle, twin stick, AUTOSAVE, RETRY JOBS,
// FRENZY RESPAWN. INFINITE LIVES off in both.
enum Style
{
    kClassicStyle,
    kEnhancedStyle,
};
void ApplyStyle(Style style);
} // namespace PortSettings
