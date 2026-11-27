# Building box64 for the port

The port runs runeloader (a 32-bit x86 Linux program) with box64's Box32
mode on aarch64. `build.sh` cross-compiles box64 from a pinned tag in a
container and checks the result. `../tools/arm_smoke.sh` then runs that
binary on an x86 PC (qemu-user) against runeloader and a few probe programs.

| Item | Value |
|---|---|
| box64 | v0.4.4, commit `2f130fab1d6e1a4ee8a71dc60cfdfcc839ad192a` (https://github.com/ptitSeb/box64, latest release when this was written) |
| Build image | `localhost/box64-build:focal`, from [../containers/box64-build.Containerfile](../containers/box64-build.Containerfile): `docker.io/library/ubuntu:20.04` (`sha256:c664f8f86ed5a386b0a340d981b8f81714e21a8b9c73f658c4bea56aa179d54a`), gcc 9.4.0 (`gcc-aarch64-linux-gnu` 4:9.3.0-1ubuntu2), `libc6-dev-arm64-cross` 2.31-0ubuntu9.9cross1, ninja 1.10.0 |
| CMake | Kitware 3.31.6 (`cmake-3.31.6-linux-x86_64.tar.gz`, sha256 `5a1133ff103c71eb5120e2cc3de922733e7d8a26a98ae716397e8676adb367bf`): box64 needs 3.19, Ubuntu 20.04 has 3.16 |
| Output `build/box64/box64` (shipped, stripped) | sha256 `6c52f8b3fa7f47ff21f556145b4ac9f6c334822bd42a6cc3464bd8f266921118`, 28 MB |
| Output `build/box64/box64.debug` (not shipped) | sha256 `b56682c8d573debaeb817e909abe584d107311f1b762e69f47e78c158b6800e2` |

The build is reproducible: it exports the commit with `git archive`, sets
`SOURCE_DATE_EPOCH` to the commit date (box64 embeds `__DATE__`/`__TIME__`)
and gave the same sha256 on two runs.

## Prerequisites

- A Linux x86-64 host with **podman** (rootless works), bash, git, curl.
- Network access the first time (box64 clone, CMake, the Ubuntu packages of
  the image: about 300 MB).
- 6 GB of RAM for the container (`BOX64_MEMORY`, default `6g`) and `JOBS`
  (default and maximum 6) cores. A build takes a few minutes on 6 cores.

## Build

```sh
source/box64/build.sh
```

It clones the tag into `build/box64/src/box64` (and refuses any other
commit), exports the commit to `build/box64/work`, builds the image if it does
not exist (it is never rebuilt implicitly), configures and builds in
`build/box64/obj`, strips into `build/box64/box64`, then checks that the file
is an aarch64 executable and that no symbol needs a glibc newer than 2.34.
The newest one it needs is **GLIBC_2.29** (NEEDED: libc, libm, libdl, librt,
libpthread, libresolv, libutil), so it runs on firmware with glibc 2.29 or
later, muOS (>= 2.34) included.

## Settings

| CMake option | Value | Why |
|---|---|---|
| `ARM64` | ON | The generic aarch64 target. box64's dynarec detects the CPU features (ASIMD, CRC32, atomics, ...) at run time. The per-SoC options (`RK3326`, `RPI3ARM64`, ...) set compiler flags (`-mcpu`, `-march` with `+crypto`) and a few board-specific code paths (`core.c`, `fileutils.c`); none exists for the Allwinner H700 (4x Cortex-A53). `RPI3ARM64` is the one that tunes for the A53 but it also defines `RPI`; the generic target with `-mtune=cortex-a53` gives the same scheduling without assuming extensions the H700 may not have. |
| `ARM_DYNAREC` | ON | The JIT. The interpreter alone is far too slow for a game. |
| `BOX32` | ON | Runs 32-bit x86 ELF programs, runeloader being one. |
| `BOX32_BINFMT` | OFF | Only registers a binfmt_misc handler. Handhelds have none, and the launcher runs `box64 bin/runeloader` itself. |
| `CMAKE_BUILD_TYPE` | RelWithDebInfo | `-O2 -g`; the debug info goes to `box64.debug` when stripping. |
| `CMAKE_C_FLAGS`, `CMAKE_ASM_FLAGS` | `-mtune=cortex-a53` | Schedules box64's own code (the emulator loop, wrappers) for the H700's in-order cores. |
| `NOGIT` | ON | Skips `git describe`, there is no `.git` in the exported tree. |
| `SAVE_MEM` | OFF (default) | Trades dynarec speed for RAM; the game needs the speed, and its 1 GB budget is the game's, not the dynarec's. |

Box32 needs nothing else for the loader's low fixed addresses
(0x10000000-0x11200000) or for 32-bit `mmap` hints: it reserves the address
space above 4 GiB itself ("Memory higher than 32bits reserved" in the log),
so the smoke tests below needed no option for them.

## What Box32 does not forward

Box32 forwards a fixed list of library functions (`src/wrapped32/*_private.h`
in the box64 source). A function that is not in the list is not resolved at
all: the program dies at its first call with
`PltResolver32: Symbol X not found`. In v0.4.4 three symbols that
runeloader links against are missing:

| Symbol | Library | Used by | Note |
|---|---|---|---|
| `SDL_GetTicks64` | libSDL2 | `src/video.c` | `SDL_GetTicks` is wrapped. |
| `getservbyname_r` | libc | `src/wsock32.c` | `getservbyname` is wrapped. |
| `getservbyport_r` | libc | `src/wsock32.c` | `getservbyport` is commented out too. |

The check is `nm -D --undefined-only build/runeloader` against the active
`GO...(name` entries of the wrapper lists; run it again whenever the loader
links a new libc, SDL2 or OpenAL function. `arm_smoke.sh build-loader`
supplies stand-ins for the three so the smoke test can go on; the loader
itself has to stop using them (see the report to the integrator).

## Smoke tests without a device

```sh
source/tools/arm_smoke.sh build        # compile the i386 probes (i386 container)
source/tools/arm_smoke.sh probes       # hello mmap_fixed tebfs signals sdlgl openal
source/tools/arm_smoke.sh loader       # build/runeloader /game/System/Rune.exe
source/tools/arm_smoke.sh build-loader && source/tools/arm_smoke.sh loader-stubs
```

[../containers/aarch64-test.Containerfile](../containers/aarch64-test.Containerfile)
is an Ubuntu 24.04 amd64 image with `qemu-user-static` and the arm64 libraries
box64 forwards to (libc, libSDL2, libopenal, libEGL, libGLESv2 and Mesa's
llvmpipe for headless GLES 2). It is 24.04, not 22.04: 22.04's SDL 2.0.20 has
no `offscreen` video driver and its qemu 6.2 is OOM-killed by box32's 1 TiB
`MAP_NORESERVE` reservation. `arm_smoke.sh` mounts the box64 binary, the
probes, `source/runeloader` (at `/work`), the game copy (at `/game`) and
`build/libs.aarch64` (the bundled OpenAL) into it, with the box64 settings of
the launcher, `SDL_VIDEODRIVER=offscreen`, `ALSOFT_DRIVERS=null` and a
timeout (`SMOKE_TIMEOUT`, default 120 s).

The probes (`../tools/arm_smoke/*.c`, i386 programs) check the assumptions
runeloader makes about Box32:

| Probe | Checks |
|---|---|
| `hello` | A 32-bit program runs at all. |
| `mmap_fixed` | `MAP_FIXED` mappings at 0x10000000-0x11200000 and 32-bit `mmap` hints. |
| `tebfs` | `set_thread_area`, a far `mov fs` load and `fs:[0x18]` (the TEB self pointer), copied from `core_thread.c`. |
| `signals` | A SIGSEGV and a SIGFPE handler that reads `si_addr`, the register context and rewrites `EIP` (what structured exception handling needs). |
| `sdlgl` | SDL_Init, an offscreen GLES 2 window, `GL_RENDERER`, a cleared pixel read back. |
| `openal` | `libopenal.so.1` found through `LD_LIBRARY_PATH`, a source played. |

## Results (box64 v0.4.4 under qemu-user 8.2.2, launcher settings)

All six probes pass. `signals` needs `BOX64_DYNAREC_DIV0=1`: without it the
dynarec lets a divide by zero produce 0, as ARM does, and no SIGFPE arrives
(the launcher sets it).

runeloader, built from the tree plus the stand-ins of `build-loader` (the
three symbols above, and whatever the other packages had not written yet),
runs the game under box64: PE modules map at their preferred bases (0x10000000
to 0x11200000), imports bind, the fs-based TEB works, `Engine.dll`,
`Core.dll`, `Window.dll`, `WinDrv.dll`, `Render.dll`, `SoftDrv.dll`,
`D3DDrv.dll` and `ALAudio.dll` load and initialise, SDL creates its offscreen
GLES 2 window on llvmpipe (`GL_RENDERER llvmpipe`), the main menu renders, a
scripted click starts a new game, the first level renders and the scripted
walk and mouse look move Ragnar (`RL_INPUT_SCRIPT`, `RL_FRAMEDUMP`, see the
top of `src/video.c`). A scripted `quit` ends the process with exit 0. The
dynarec is on throughout (no `BOX64_DYNAREC=0` needed).

qemu is not a device. Its signal delivery and `mprotect` handling differ from
the kernel's, and it is slow (the game's start takes minutes), so a failure
here is a lead, not a verdict: run again with `BOX64_DYNAREC=0` (box64's
interpreter) to tell a dynarec problem from a qemu or box64 one, and treat
speed figures from qemu as meaningless.
