# runeloader

runeloader runs the Windows build of Rune Classic (the Steam release, v1.10)
on Linux without Wine. It is a 32-bit x86 Linux program that maps the game's
own PE modules (`Rune.exe`, `Core.dll`, `Engine.dll`, `RuneI.dll`, the
renderers, ...) into its address space and supplies the roughly 500 Win32
functions they import, on top of SDL2, OpenGL ES 2 and OpenAL.

On ARM handhelds, [box64](https://github.com/ptitSeb/box64) runs runeloader
in its 32-bit mode and forwards libc, SDL2, OpenAL and GL calls to the
device's native libraries, so only the game's own x86 code is translated.

## How it works

- **Loader core** (`src/core_*.c`, `src/main.c`): maps PE images at their
  preferred base (relocating when needed), binds imports to other game
  modules or to runeloader's built-in DLLs, runs `DllMain`, and gives every
  thread a TEB reachable through `fs:` as Windows code expects. Imports
  nobody implements bind to stubs that name the missing function when
  called. Paths: the game sees its folder as `C:\Rune`; file names match
  case-insensitively.
- **Built-in DLLs** (`src/<dll>_*.c`): kernel32, the VS2008 C runtime
  (msvcr90/msvcp90) including MSVC C++ exception handling and SEH, user32
  and gdi32 (windows, messages and input over SDL2; software frames drawn
  through GLES2), DirectDraw 7 / Direct3D 7 for the game's D3D renderer
  (on GLES2), winmm, Winsock, OpenAL (forwarded to the host's OpenAL Soft),
  a registry with the keys the Steam installer creates, and a Steam API
  stand-in. `docs/imports.tsv` lists every import and who implements it.

## Building

The build runs in a 32-bit Debian 12 container (podman):

```sh
podman build --arch 386 -t localhost/runeloader-i386:bookworm \
  -f ../containers/i386.Containerfile ../containers
./rl.sh make -j4          # build/runeloader
```

## Running

```sh
build/runeloader [--log=info|debug|trace] [--trace] <game>/System/Rune.exe
```

`<game>` is a copy of the Steam Rune Classic folder (the game writes its
ini files, logs and saves there). Environment:

| Variable | Meaning |
|--|--|
| `RL_LOG` | log level: `error`, `warn`, `info` (default), `debug`, `trace` |
| `RL_TRACE=1` | log every call into runeloader (with `RL_LOG=trace`) and keep the last 64 for crash reports |
| `RL_WINDOW=WxH` | desktop window of that size instead of fullscreen |
| `RL_FRAMEDUMP=dir` | write presented frames as PPM (every `RL_FRAMEDUMP_EVERY`-th, default 30) |
| `RL_INPUT_SCRIPT=file` | scripted input for headless tests (format in `src/video.c`) |
| `RL_VSYNC=0` | no vsync |
| `RL_FILTER=nearest` | nearest-neighbour scaling instead of linear |
| `RL_RELMOUSE=1` | relative mouse mode in a desktop window too |
| `RL_GL_DEPTH=n` | depth bits of the window's framebuffer (default 16) |
| `RL_DIALOG_RESULT=n` | what modal dialogs return (default IDCANCEL, 2) |
| `RL_MSGBOX_RESULT=n` | what message boxes return (default OK/Yes) |

`tools/run_headless.sh` runs the game in the container with the offscreen
SDL driver and converts the dumped frames to PNG.

## box64 compatibility

runeloader has to work under box64's 32-bit mode, which forwards library
calls to native aarch64 libraries. Things that do not survive that, found by
running the unit tests under box64 (box64 v0.4.4):

- `fnsave`/`frstor` lose the x87 registers: `crt_x87.S` spills with
  `fstpt`/`fldt` instead. x87 precision control is not emulated.
- `pthread_key_create` crashes: use `__thread`.
- `pthread_getattr_np` reports box64's own stack: `core_thread.c` derives
  stack bounds from the stack pointer when they do not contain it.
- `setenv` does not update the 32-bit `environ`: the environment lives in
  `core_env.c`.
- `SDL_GetTicks64`, `getservbyname_r`, `getservbyport` and `nftw` are not
  forwarded; `ioctl(FIONREAD)` does not write its result back.
- A reference to `__libc_stack_end` (a copy relocation against `ld.so`)
  stops the program from loading.

`../tools/arm_smoke.sh run /work/build/test_<package>` runs a unit test under
box64 through qemu-user (see the script for the container it needs); do that
after changing anything that touches libc, SDL or OpenAL.

## Licence

LGPL-2.1-or-later. Parts follow or are ported from Wine (credited in the
source).
