#!/bin/sh
# Builds and runs the win package unit tests (user32, gdi32, imm32, comctl32,
# comdlg32 and the SDL2/GLES2 video layer) in the i386 container. The video
# tests use SDL's offscreen driver (EGL pbuffer, Mesa llvmpipe), dump frames
# to build/test_win_frames and play the input script below.
# Usage: tests/run_win.sh   (from anywhere)
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
cat > build/test_win_input.txt <<'EOF'
# Scripted input for tests/test_win.c (times are seconds since video init).
1.00 key A down
1.05 key A up
1.10 key SHIFT down
1.15 tap 1
1.35 key SHIFT up
1.40 tap RETURN
1.55 tap BACK
1.70 tap ESCAPE
1.85 tap LEFT
2.00 key ALT down
2.05 key X down
2.10 key X up
2.15 key ALT up
2.30 mouse 10 5
2.45 mouse -3 4
2.60 button left down
2.65 button left up
2.75 wheel 1
2.85 screenshot
2.95 quit
EOF
exec ./rl.sh sh -c 'rm -rf build/test_win_frames && gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -mstackrealign -mincoming-stack-boundary=2 \
  -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
  -Iinclude $(sdl2-config --cflags) -o build/test_win \
  tests/test_win.c src/core_*.c src/core_thunks.S \
  src/user32_base.c src/user32_class.c src/user32_window.c src/user32_msg.c src/user32_paint.c \
  src/user32_dialog.c src/user32_misc.c src/gdi32.c src/gdi32_blit.c src/win_misc.c src/video.c \
  $(sdl2-config --libs) -lopenal -lm -ldl -lpthread && \
  SDL_VIDEODRIVER=offscreen RL_WINDOW=320x240 RL_FILTER=nearest RL_VSYNC=0 RL_SOFTCURSOR=1 \
  RL_FRAMEDUMP=build/test_win_frames RL_FRAMEDUMP_EVERY=1 RL_INPUT_SCRIPT=build/test_win_input.txt \
  RL_LOG=${RL_LOG:-warn} build/test_win'
