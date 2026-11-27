# runeloader conventions

runeloader runs the Steam (Windows, v1.10) build of Rune Classic on Linux:
it maps the game's PE modules (`Rune.exe`, `Core.dll`, `Engine.dll`, ...)
into a 32-bit x86 Linux process and implements the Win32 functions they
import. On the handheld (aarch64, muOS) box64's 32-bit mode ("box32") runs
the loader and forwards libc, SDL2, OpenAL, EGL and GL to native libraries.

## Layout

- `include/win32.h`: Win32 types and structures (Windows ABI: 16-bit `WCHAR`,
  8-byte aligned 64-bit fields, `WINAPI` = stdcall).
- `include/rl.h`: core API (logging, export registry, modules, threads/TEB,
  handle table, path translation, string helpers).
- `include/rl_video.h`: host window, GLES2 and input layer (`src/video.c`).
- `src/core_*.c`, `src/core_thunks.S`, `src/main.c`: the loader core.
- `docs/imports.tsv`: every function the game imports from a system DLL,
  which game module imports it, and the work package that implements it.
- One or more `src/<package>_*.c` files per work package.

Only the integrator edits `include/win32.h`, `include/rl.h`,
`include/rl_video.h`, `src/core_*`, `src/main.c`, `Makefile` and `rl.sh`.
Put structures and declarations a package needs in its own
`include/<package>_*.h`. If you need a core change, work around it and list
it under "core requests" in your report.

## Implementing a function

```c
static BOOL WINAPI k32_CloseHandle(HANDLE h)
{
    return rl_handle_close(h);
}
RL_EXPORT("kernel32.dll", "CloseHandle", k32_CloseHandle);
```

- The DLL name is lower case. Implementations are `static` with a package
  prefix, so they never clash with glibc (`malloc`, `fopen`, ...).
- Calling conventions: `WINAPI` (stdcall) for the Win32 API and COM methods;
  `CDECL` for the C runtime (msvcr90), OpenAL and the flat Steam API, and for
  every variadic function (`wsprintfW`, `printf`); `THISCALL` for C++ member
  functions (msvcp90, `std::exception`). A wrong convention corrupts the
  stack, so check each one.
- Variables (`_acmdln`, `_adjust_fdiv`) use `RL_EXPORT_DATA`.
- Ordinal-only imports (`wsock32.dll`, `comctl32.dll`) use `RL_EXPORT_ORD`.
- Windows strings are UTF-16 `WCHAR`. Never use glibc's `wchar_t` or `wcs*`
  functions on them; use the `rl_*` helpers in `rl.h`.
- Failures set the last error (`rl_set_last_error`) as Windows does.
- `TRACE` for per-call detail, `FIXME` for partial implementations, `WARN` /
  `ERR` for problems. Log level: `RL_LOG=trace|debug|info|warn|error`.
- Imports nobody implements bind to a stub that aborts with
  `unimplemented function dll!name called from module+offset`.
- `RL_TRACE=1` logs every call into runeloader and keeps the last 64 for
  crash reports.

## Building and testing

Everything builds and runs in the i386 container (`localhost/runeloader-i386:bookworm`)
through `./rl.sh`, which mounts this directory at `/work` and a writable
reflinked copy of the game at `/game`:

```sh
./rl.sh make -j4                                     # the loader: build/runeloader
./rl.sh build/runeloader /game/System/Rune.exe       # run the game
```

Unit tests: `tests/test_<package>.c`, built against the core and your own
files only, so other packages' unfinished work cannot break them:

```sh
./rl.sh sh -c 'gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Iinclude $(sdl2-config --cflags) -o build/test_<package> \
  tests/test_<package>.c src/core_*.c src/core_thunks.S <your src files> \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread && build/test_<package>'
```

Call `rl_thread_attach()` first (it creates the TEB that `fs:` and the last
error live in). Reach implementations with `rl_builtin_lookup(dll, name, 0)`
and cast `->addr` to a pointer of the right calling convention. Put the
command in `tests/run_<package>.sh`.

C++ test DLLs with MSVC ABI (exceptions, `thiscall`) can be built in the same
container with clang 14 and lld: `clang --target=i686-pc-windows-msvc
-fms-extensions -fexceptions -fcxx-exceptions -c t.cpp`, then `lld-link /dll
/noentry /nodefaultlib t.obj msvcr90.lib` with an import library from
`llvm-dlltool -m i386 -d msvcr90.def -l msvcr90.lib`.

The game is in `/game` inside the container (`../../build/testgame` on the
host); the pristine Steam copy, `../../Rune Classic`, is never modified.
Disassemble game code with `objdump -d -M intel --start-address=...`
on the host or in the container; `objdump -p` lists a module's imports.

## Resource limits

The machine is shared with other heavy work. Use at most `-j4`, keep
containers memory-capped (`rl.sh` caps at 3 GB) and do not leave the game
or test processes running.

## Licence

runeloader is LGPL-2.1-or-later. You may consult Wine's source for
semantics and port small pieces of it, crediting Wine in a comment. Do not
use code from non-free sources.

## Style

C11 (gnu11), 4-space indentation, K&R braces, as in the core files.
Comments say why, not what. No git commits.
