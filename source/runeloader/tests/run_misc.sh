#!/bin/sh
# Builds and runs the misc package unit tests (advapi32, shell32, ole32,
# winmm, wsock32, openal32, steam_api) in the i386 container. OpenAL uses
# its null backend, so no sound device is needed.
# Usage: tests/run_misc.sh   (from anywhere)
set -eu
cd "$(dirname "$0")/.."
exec ./rl.sh sh -c 'mkdir -p build && gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -Iinclude $(sdl2-config --cflags) -o build/test_misc \
  tests/test_misc.c src/core_*.c src/core_thunks.S \
  src/advapi32.c src/shell32.c src/ole32.c src/winmm.c src/wsock32.c src/openal32.c src/steam_api.c \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread && ALSOFT_DRIVERS=null build/test_misc'
