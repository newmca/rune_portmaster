#!/bin/bash
# Runs the game headless in the i386 container for a fixed time, with frame
# dumps and optional scripted input, and converts the frames to PNG.
#   tools/run_headless.sh [seconds] [input-script] [-- game arguments]
# Frames: build/frames/frame_*.png; log: build/run.log.
set -uo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
secs=${1:-30}
script=${2:-}
shift $(( $# >= 2 ? 2 : $# ))
[ "${1:-}" = "--" ] && shift
rm -rf "$here/build/frames" && mkdir -p "$here/build/frames"
export SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen}
export ALSOFT_DRIVERS=${ALSOFT_DRIVERS:-null}
export RL_FRAMEDUMP=/work/build/frames
export RL_FRAMEDUMP_EVERY=${RL_FRAMEDUMP_EVERY:-30}
export RL_WINDOW=${RL_WINDOW:-640x480}
[ -n "$script" ] && export RL_INPUT_SCRIPT=/work/${script#$here/}
RUNE_GAME=${RUNE_GAME:-} "$here/rl.sh" timeout -s INT "$secs" ${RL_BIN:-build/runeloader} /game/System/Rune.exe "$@" > "$here/build/run.log" 2>&1
status=$?
echo "exit status $status" >> "$here/build/run.log"
python3 -I "$here/tools/ppm2png.py" "$here"/build/frames/*.ppm 2>/dev/null | tail -3
tail -25 "$here/build/run.log"
