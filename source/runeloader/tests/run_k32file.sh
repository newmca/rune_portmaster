#!/bin/sh
# Builds and runs the k32file unit tests in the i386 container.
# Usage: tests/run_k32file.sh   (from anywhere)
set -eu
cd "$(dirname "$0")/.."
exec ./rl.sh sh -c 'mkdir -p build && gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -Iinclude $(sdl2-config --cflags) -o build/test_k32file \
  tests/test_k32file.c src/core_*.c src/core_thunks.S src/k32_file*.c \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread && build/test_k32file'
