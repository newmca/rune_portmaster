#!/bin/sh
# Builds and runs the "eh" package unit tests (SEH + the MSVC C++ exception
# runtime) in the i386 container.
#
# Step 1 builds a real MSVC-ABI C++ module, build/eh/ehtest.dll, with clang
# targeting i686-pc-windows-msvc and lld-link, against import libraries for
# msvcr90/kernel32 made from tests/eh/*.def. It emits the same FuncInfo /
# ThrowInfo tables and _CxxThrowException / __CxxFrameHandler3 /
# _except_handler3 calls the game's own modules do.
#
# Step 2 builds the C driver against the runeloader core, the eh package and
# the (already complete) crt package it depends on for malloc / operator new /
# memcpy, loads ehtest.dll with runeloader's loader, and runs the tests.
#
# Usage: tests/run_eh.sh   (from anywhere)
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/eh

exec ./rl.sh bash -c '
set -e
cd /work
mkdir -p build/eh

# --- Step 1: the MSVC C++ test DLL ---
( cd build/eh
  llvm-dlltool -m i386 -k -d /work/tests/eh/msvcr90.def -l msvcr90.lib
  llvm-dlltool -m i386 -k -d /work/tests/eh/kernel32.def -l kernel32.lib
  clang --target=i686-pc-windows-msvc -fms-extensions -O2 \
      -c /work/tests/eh/stub.c -o stub.obj
  clang --target=i686-pc-windows-msvc -fms-extensions -fexceptions -fcxx-exceptions \
      -Wno-exceptions -O2 -c /work/tests/eh/ehtest.cpp -o ehtest.obj
  lld-link /dll /noentry /nodefaultlib /dynamicbase /out:ehtest.dll \
      ehtest.obj stub.obj msvcr90.lib kernel32.lib
  # Mark eh_se_translate /EHa (clang 14 cannot): clear its FuncInfo sync bit.
  python3 /work/tests/eh/patch_async.py ehtest.dll
)

# --- Step 2: the driver ---
gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -Iinclude $(sdl2-config --cflags) -o build/test_eh \
  tests/test_eh.c src/core_*.c src/core_thunks.S \
  src/seh.c src/seh_asm.S src/crt_*.c src/crt_*.S \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread

RL_LOG=${RL_LOG:-warn} build/test_eh
'
