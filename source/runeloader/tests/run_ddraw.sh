#!/bin/sh
# Builds and runs the ddraw package unit tests (DirectDraw 7 / Direct3D 7 on
# GLES2) in the i386 container, on SDL's offscreen driver (EGL pbuffer,
# Mesa llvmpipe). Presented frames are dumped to build/test_ddraw_frames
# and checked by the test. RL_VIDMEM_MB bounds the video memory test.
# Usage: tests/run_ddraw.sh   (from anywhere)
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
exec ./rl.sh sh -c 'rm -rf build/test_ddraw_frames && gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -Iinclude $(sdl2-config --cflags) -o build/test_ddraw \
  tests/test_ddraw.c src/core_*.c src/core_thunks.S \
  src/ddraw.c src/ddraw_format.c src/ddraw_gl.c src/ddraw_surface.c src/d3d7.c src/d3d7_device.c src/d3d7_draw.c \
  src/video.c \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread && \
  SDL_VIDEODRIVER=offscreen RL_WINDOW=640x480 RL_VSYNC=0 RL_VIDMEM_MB=32 \
  RL_FRAMEDUMP=build/test_ddraw_frames RL_FRAMEDUMP_EVERY=1 \
  RL_LOG=${RL_LOG:-warn} build/test_ddraw'
