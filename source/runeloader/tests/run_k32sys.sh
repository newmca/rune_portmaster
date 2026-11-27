#!/bin/sh
# Builds and runs the k32sys unit tests in the i386 container.
cd "$(dirname "$0")/.." || exit 1
exec ./rl.sh sh -c 'mkdir -p build && gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Iinclude $(sdl2-config --cflags) -o build/test_k32sys \
  tests/test_k32sys.c src/core_*.c src/core_thunks.S src/k32_sys_*.c src/k32_info.c src/k32_nls.c \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread && build/test_k32sys'
