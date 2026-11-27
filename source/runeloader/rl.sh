#!/bin/bash
# Runs a command in the i386 build container with this directory at /work
# and a writable test copy of the game (RUNE_GAME, default
# ../../build/testgame, a reflinked copy of "Rune Classic") at /game.
#   ./rl.sh make -j8
#   ./rl.sh build/runeloader /game/System/Rune.exe
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
game=${RUNE_GAME:-$here/../../build/testgame}
image=${RL_IMAGE:-localhost/runeloader-i386:bookworm}
extra=()
lock=()
# Several builds may share build/; full makes take turns (-o: the lock is
# not inherited by podman's helpers, so it is released when make exits).
if [ "${1:-}" = make ]; then
  mkdir -p "$here/build"
  lock=(flock -o "$here/build/.make.lock")
fi
exec "${lock[@]}" podman run --rm -i --arch 386 --memory "${RL_MEMORY:-3g}" \
  -v "$here:/work:z" -v "$game:/game:z" "${extra[@]}" \
  -e 'RL_*' -e 'SDL_*' -e 'ALSOFT_*' -e 'LIBGL_*' -e 'MESA_*' \
  -w /work "$image" "$@"
