#!/bin/sh
# Builds and runs the crt unit tests (msvcr90/msvcp90) in the i386 container.
set -e
cd "$(dirname "$0")/.."
./rl.sh sh -c 'gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter -Iinclude $(sdl2-config --cflags) \
  -o build/test_crt tests/test_crt.c src/core_*.c src/core_thunks.S \
  src/crt_*.c src/crt_*.S src/msvcp90.c src/seh.c src/seh_asm.S \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread && build/test_crt'
