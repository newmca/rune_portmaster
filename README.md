## Notes

Thanks to Human Head Studios for Rune, to Gathering of Developers for publishing it, and to the box64 developers, whose Box32 mode makes the game's 32-bit x86 code run on a handheld.

The port needs your own copy of [Rune Classic](https://store.steampowered.com/app/210950/Rune_Classic/) from Steam (the Windows release, v1.10, app 210950). The game files are not part of the package, and the package does not modify them: it runs the game's own Windows modules (`Rune.exe`, `Engine.dll`, `Core.dll`, the renderers) as they are.

## Status

Experimental. Tested so far without a handheld:

- On an x86 PC (runeloader run directly): the game starts at the main menu, loads levels and plays (scripted mouse look, movement and attacks) with the Direct3D renderer (on GLES 2) and with the software renderer. Sound and music come out of OpenAL (checked in a recording of the output), and the game writes its checkpoint save; loading a save has not been tried.
- Under box64 on aarch64, emulated with qemu-user on that PC: the same build and the same box64 binary that the package ships start the game, show the main menu and load levels with the Direct3D renderer. qemu is far slower than a device and says nothing about speed.
- Not tested yet: a real H700 device (speed, the Mali GPU driver, the muOS display and input path).

If it fails on a device, `ports/runeclassic/log.txt` has runeloader's log (each problem names the Windows function or the module and offset involved) and `gamedata/System/Rune.log` the game's own. Two empty files change how the port starts:

- `ports/runeclassic/debug`: a detailed runeloader log, including per-frame renderer statistics.
- `ports/runeclassic/softdrv`: the game's software renderer instead of Direct3D (slower, but it does not use the GPU at all). Delete the file to go back.

## Installation

Copy the contents of the Steam install folder (the folder that holds `System`, `Maps`, `Textures`, `Sounds`, `Music` and `Video`; on Windows `C:\Program Files (x86)\Steam\steamapps\common\Rune Classic`) into `ports/runeclassic/gamedata/`, so that `ports/runeclassic/gamedata/System/Rune.exe` exists. The launcher says so and quits if it does not find `System/Rune.exe`, `System/Engine.dll`, `System/Core.u` and `Maps`.

Saved games, logs and screenshots stay in `gamedata/` where the game writes them. The settings (`Rune.ini`, `User.ini`) are in `conf/`; the launcher copies the port's defaults there on the first start and binds them over the files in `gamedata/System/`. Delete a file in `conf/` to get the defaults back.

## How it runs

Rune Classic is a Windows game, so there is nothing to run natively. The port has two parts:

- **runeloader** (`bin/runeloader`) is a small Wine-like loader. It maps the game's PE modules into a 32-bit x86 Linux process and implements the Win32 functions they import (kernel32, user32, gdi32, the Visual C++ 2008 runtime, DirectDraw 7 and Direct3D 7, winmm, Winsock, a Steam API stand-in) on top of SDL2, OpenGL ES 2 and OpenAL. It is LGPL-2.1-or-later, and `source/runeloader/` holds its source.
- **box64** (`box64/box64`) runs runeloader. Its Box32 mode runs 32-bit x86 programs on aarch64 without 32-bit ARM libraries, and forwards libc, SDL2 and OpenAL calls to the device's native libraries, so only the game's own code is translated.

The OpenAL library (OpenAL Soft) and the two libraries it links against (`libsndio`, `libbsd`) come from Ubuntu 20.04 and are in `libs.aarch64/`, in case the firmware has no `libopenal.so.1`.

## Settings

`config/Rune.ini` is the game's Steam `Rune.ini` with these changes, for the handheld:

| Setting | Value | Why |
|--|--|--|
| `GameRenderDevice` | `D3DDrv.D3DRenderDevice` | Steam's default, the hardware renderer. runeloader implements the DirectDraw 7 and Direct3D 7 calls it makes on OpenGL ES 2. `SoftDrv.SoftwareRenderDevice`, the software renderer, is still in the file as a commented line; it also works, but much more slowly, with `StartupFullscreen=False` and `UseDirectDraw=False`. |
| `FullscreenViewportX/Y`, `WindowedViewportX/Y` | the screen size | The launcher sets them from `DISPLAY_WIDTH` and `DISPLAY_HEIGHT` on every start (640x480 in the file), so the game renders at the screen's own resolution. |
| `[URL]` `Video` | empty | Skips the intro video. Decoding its 1280x720 Theora stream in translated x86 code would be slow; the game starts at the main menu. Set it back to `intro.ogv` to see it. |
| `LowDetailTextures` | `True` | Less texture memory (the devices have 1 GB) and less to upload. |
| `SkinDetail`, `TextureDetail` | `Medium` | The same. |
| `[D3DDrv.D3DRenderDevice]` `DetailTextures`, `HighDetailActors`, `ShinySurfaces` | `False` | Each costs an extra rendering pass or more geometry for the translated CPU code to animate. |
| `[ALAudio.ALAudioSubsystem]` `Channels` | `16` | Fewer voices to mix. |

`config/User.ini` is the game's `DefUser.ini` with the bindings the gamepad mapping needs:

| Key | Action |
|--|--|
| `5` / `6` | `NextWeapon` / `PrevWeapon` |
| `7` / `8` | `InventoryPrevious` / `InventoryNext` |
| `V` / `B` | `camerain` / `cameraout` (third-person camera distance) |
| `X` | `Use` (the game's default `Use` key is Ctrl, which stays) |

## Controls

Every button sends a key, as in the Unreal port. The mapping is in `runeclassic.gptk`, and the bindings in `conf/User.ini`.

| Button | Key | Action |
|--|--|--|
| Left stick | W, A, S, D | Move / strafe |
| Right stick | Mouse | Look; moves the cursor in menus |
| R1 | Left mouse button | Attack; click in menus |
| R2 | Right mouse button | Defend (block) |
| L1 | Q | Throw the weapon |
| L2 | X | Use |
| A | Space | Jump |
| B | C | Crouch |
| X | E | Rune power |
| Y | F5 | Quick save |
| D-pad up / down | 5 / 6 | Next / previous weapon |
| D-pad left / right | 7 / 8 | Previous / next inventory item |
| L3 / R3 | V / B | Camera closer / farther |
| Start | Escape | Menu |
| Select | Enter | Enter in menus (in the game it also attacks, as on the PC) |

The weapons of Rune's four slots can still be reached with the number keys 1 to 4 on a keyboard.

## Compile

box64 and the OpenAL libraries are built and fetched by scripts in this repository, runeloader is built in its own container. With podman installed:

```
source/box64/build.sh            # build/box64/box64, see source/box64/BUILD.md
source/tools/fetch_openal.sh     # build/libs.aarch64/
cd source/runeloader && ./rl.sh make -j4   # build/runeloader, see its README.md
source/tools/stage_port.sh       # copies the three into runeclassic/
```

`source/tools/arm_smoke.sh` runs box64 and runeloader on an x86 PC through qemu-user, to check that the 32-bit side works under box64 without a device; `source/box64/BUILD.md` explains what it checks.

## Licences

- box64: MIT, by ptitSeb and contributors (`licenses/LICENSE.box64.txt`).
- OpenAL Soft: LGPL-2.1 or later, built by Ubuntu as `libopenal1` 1.19.1-1 for focal; its source is the Ubuntu source package `openal-soft`. `libsndio` (ISC) and `libbsd` (BSD) are the Ubuntu 20.04 packages `libsndio7.0` and `libbsd0`. Their copyright files are in `licenses/`.
- runeloader: LGPL-2.1-or-later (`licenses/LICENSE.runeloader-LGPL-2.1.txt`). Parts follow Wine's implementation and are credited in the source.
- Rune and Rune Classic belong to Human Head Studios and Gathering of Developers; the game is not included.
