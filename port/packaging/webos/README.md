# reG2 for LG webOS TVs

reG2 for 32-bit ARM LG TVs with webOS, with SDL-webOS 3.4.16. Tested on webOS 5 (2020 models). Install
`reG2-webos-arm.ipk` with the Homebrew Channel, or with `ares-install` on a TV in Developer Mode.

GTA2's files are not included. Put your own GTA2 for PC on a USB stick, or in the TV's own storage
(`/media/internal`, for example with `scp`), at the top or in a folder with "GTA" in its name:

- an installed GTA2 folder (the one that holds `data`), or
- the free 2004 release's installer (`GTA2.exe`, also named `GTA2INSTALLER.exe`), or a `.zip`, `.7z` or `.iso` of
  the game, with "gta" in its name. Other installers (NSIS, Inno Setup) can't be read: install them on a PC first
  and copy the folder.

On the first start the game's files are copied to `<app folder>/game`, with a progress bar; the installer is only
read. If nothing is found, a screen says what to copy. The app does not run as root: a file copied as root over SSH
may be root's alone, and the screen then names it. Make it readable (`chmod 644 <file>`, or `chmod -R a+rX` for a
folder) and start the app again.

CHOOSE YOUR STYLE has CLASSIC selected on the TV: ENHANCED's lights and shadows are too heavy for the TVs' GPUs
(a webOS 5 TV draws CLASSIC at its 50 Hz, ENHANCED at about 10 to 12 fps). GRAPHICS > PRESET changes it later.

## Controls

A gamepad works best: a DualSense, DualShock 4, Xbox, Switch Pro, Logitech or other USB or Bluetooth pad, connected
before or while the game runs (pair a Bluetooth pad in the TV's settings first). Pads come from SDL-webOS and the
community database [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB), bundled as
`gamecontrollerdb.txt`. A joystick neither knows gets a generic layout (DirectInput order: buttons 1 to 4 as X, A, B,
Y); OPTIONS > CONTROLS rebinds its buttons, and a mapping of your own goes in `game/gamecontrollerdb.txt`
(SDL's format; `platform:Linux` lines are taken too). `reG2.log` names every joystick, its mapping and the first
buttons pressed.

The remote also plays:

| Remote | Game |
| --- | --- |
| Arrows | Move, steer |
| OK | Enter (menus) |
| Back | Escape (pause menu) |
| Red | Attack |
| Green | Get in or out |
| Yellow | Jump, handbrake |
| Blue | Next weapon |
| CH up / CH down | Previous weapon / special (horn) |

## Files

- `reG2.log`: the log, written on every start on the TV (the last one is kept as `reG2.previous.log`).
- `game/`: the game's files, the settings (`gta2_registry.ini`, `gta2gl.ini`) and the saves (`player/`).
  Removing or updating the app can remove them: copy `game/player` first.
- `licenses/`: the licences of reG2 (AGPL 3.0 or later, with its NOTICE), SDL 3, OpenAL Soft (LGPL), libbink (LGPL,
  the movies), SDL_GameControllerDB, and libarchive, unshield, zlib and xz, which the game links for its setup.
