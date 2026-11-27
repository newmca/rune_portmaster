#!/bin/bash
# ARM smoke tests: runs the aarch64 box64 (build/box64/box64) under
# qemu-user in the aarch64-test container, so the box32 compatibility of
# runeloader can be checked without a handheld. qemu is not the device: its
# signal and mprotect handling differ from the kernel's, so a failure here
# needs BOX64_DYNAREC=0 (box64's interpreter) to tell qemu artefacts from
# box64 problems; see source/box64/BUILD.md.
#
#   arm_smoke.sh build                  compile the i386 probes (i386 container)
#   arm_smoke.sh probes                 run all probes: hello mmap_fixed tebfs signals sdlgl openal
#   arm_smoke.sh hello|mmap_fixed|tebfs|signals|sdlgl|openal
#   arm_smoke.sh x87|fdcalls            box64 quirks runeloader works around (fnsave/frstor,
#                                       ioctl FIONREAD); compare with a native run after a
#                                       box64 upgrade (see source/runeloader/README.md)
#   arm_smoke.sh loader [args...] [-- game args...]
#                                       build/runeloader /game/System/Rune.exe; args before
#                                       -- go to runeloader, after it to the game
#   arm_smoke.sh build-loader           private loader build (build/box64/smoke/rl/runeloader): the
#                                       tree plus arm_smoke/stubs.c for imports nobody implements yet
#   arm_smoke.sh loader-stubs [args...] run that build
#   arm_smoke.sh run <i386 program> [args...]   any i386 program under box64 (paths in
#                                       the container, e.g. /work/build/test_crt)
#   arm_smoke.sh shell                  a shell in the container
#
# The box64 settings of "Rune Classic.sh" are the defaults here (BOX64_DYNAREC_DIV0=1
# is needed for the signals probe: without it the dynarec divides by zero
# silently); any BOX64_* variable in the environment overrides them.
# Environment: SMOKE_TIMEOUT (seconds, default 120), SMOKE_MEMORY (4g), SMOKE_CPUS (4), SMOKE_OUT
# (host directory mounted at /out),
# BOX64_* and RL_* variables pass through (BOX64_LOG defaults to 1).
# Mounts: box64 at /box64, probes at /smoke, source/runeloader at /work,
# the writable game copy at /game.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
box64_dir=$root/build/box64
smoke_dir=$box64_dir/smoke
libs_dir=$root/build/libs.aarch64   # source/tools/fetch_openal.sh
game=${RUNE_GAME:-$root/build/testgame}
loader_dir=$root/source/runeloader
image=${SMOKE_IMAGE:-localhost/aarch64-test:noble}
i386_image=${RL_IMAGE:-localhost/runeloader-i386:bookworm}
timeout_s=${SMOKE_TIMEOUT:-120}
# qemu 6.2 (Ubuntu 22.04) is OOM-killed when box32 reserves the address space
# above 4 GiB with 1 TiB MAP_NORESERVE mmaps; QEMU_RESERVED_VA=0x100000000
# avoids that there. qemu 8.2 (this container) handles the reservations, but
# asserts with a reserved VA, so none is set by default.

build_probes() {
  mkdir -p "$smoke_dir"
  podman run --rm --arch 386 --memory 1g -v "$here/arm_smoke:/src:ro,z" -v "$smoke_dir:/out:z" \
    "$i386_image" sh -ec '
      for p in hello mmap_fixed tebfs signals fdcalls; do
        gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -Wall -o /out/$p /src/$p.c -lpthread
      done
      gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -Wall -o /out/x87 /src/x87.c -lm
      gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -Wall $(sdl2-config --cflags) -o /out/sdlgl /src/sdlgl.c $(sdl2-config --libs)
      gcc -m32 -O1 -g -std=gnu11 -fno-pie -no-pie -Wall -o /out/openal /src/openal.c -lopenal
      file /out/hello /out/sdlgl'
}

# A private build of the current tree plus stand-ins for the few imports that
# are still unimplemented, to run the game further. Nothing is written to
# source/runeloader.
build_loader() {
  local need=() n
  for n in SetUnhandledExceptionFilter _set_se_translator wsprintfW; do
    grep -qF "$n" "$loader_dir"/src/*.c || need+=("-DNEED_$n")
  done
  echo "stubs: ${need[*]:-none}"
  # The C++ exception runtime (crt_eh.c) may not be written yet; its assembly
  # half alone does not link.
  local asms
  asms=$(ls "$loader_dir"/src/*.S | xargs -n1 basename | sed 's|^|src/|')
  [ -f "$loader_dir/src/crt_eh.c" ] || asms=$(echo "$asms" | grep -v crt_eh_asm)
  asms=$(echo $asms)
  mkdir -p "$smoke_dir/rl"
  podman run --rm --arch 386 --memory 3g -v "$loader_dir:/work:ro,z" -v "$here/arm_smoke:/stubs:ro,z" \
    -v "$smoke_dir/rl:/out:z" -w /work "$i386_image" sh -ec "
      gcc -m32 -std=gnu11 -O1 -fno-pie -mstackrealign -Iinclude -DBOX32_SHIMS ${need[*]} -c -o /out/stubs.o /stubs/stubs.c
      rm -f /out/runeloader; LDFLAGS=/out/stubs.o make -j4 OUT=/out ASMS=\"$asms\" >/dev/null
      file /out/runeloader"
}

# run_in_arm <command...>: the command runs inside the aarch64 container.
run_in_arm() {
  [ -x "$box64_dir/box64" ] || { echo "no $box64_dir/box64: run source/box64/build.sh" >&2; return 2; }
  # SMOKE_OUT=dir: a writable /out for RL_FRAMEDUMP=/out and the like.
  local out_mount=()
  [ -z "${SMOKE_OUT:-}" ] || { mkdir -p "$SMOKE_OUT"; out_mount=(-v "$SMOKE_OUT:/out:z"); }
  # -e VAR forwards only variables that are set.
  local fwd=()
  while IFS= read -r v; do fwd+=(-e "$v"); done < <(compgen -e | grep -E '^(BOX64_|BOX32_|QEMU_|RL_|LIBGL_|MESA_|SDL_|ALSOFT_|LD_)' | grep -vE '^(LD_LIBRARY_PATH|LD_PRELOAD)$')
  podman run --rm -i --memory "${SMOKE_MEMORY:-4g}" --cpus "${SMOKE_CPUS:-4}" \
    -v "$box64_dir:/box64:ro,z" -v "$smoke_dir:/smoke:ro,z" -v "$loader_dir:/work:z" -v "$game:/game:z" \
    -v "$libs_dir:/libs:ro,z" -e LD_LIBRARY_PATH=/libs "${out_mount[@]}" \
    -e BOX64_LOG="${BOX64_LOG:-1}" -e BOX64_NOBANNER=1 \
    -e BOX64_DYNAREC_BIGBLOCK=3 -e BOX64_DYNAREC_STRONGMEM=1 -e BOX64_DYNAREC_SAFEFLAGS=1 \
    -e BOX64_DYNAREC_CALLRET=2 -e BOX64_DYNAREC_X87DOUBLE=1 -e BOX64_DYNAREC_DIV0=1 \
    -e SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-offscreen}" -e ALSOFT_DRIVERS="${ALSOFT_DRIVERS:-null}" \
    -e LIBGL_ALWAYS_SOFTWARE=1 \
    "${fwd[@]}" -w /work "$image" timeout -s KILL "$timeout_s" "$@"
}

# On the device the launcher runs: box64 <i386 program>. Here qemu runs box64.
box() { run_in_arm qemu-aarch64-static /box64/box64 "$@"; }

case "${1:-probes}" in
  build) build_probes ;;
  hello|mmap_fixed|tebfs|signals|sdlgl|openal|x87|fdcalls) box "/smoke/$1" ;;
  probes)
    fail=0
    for p in hello mmap_fixed tebfs signals sdlgl openal; do
      echo "=== $p"; box "/smoke/$p" || { echo "=== $p: exit $?"; fail=1; }
    done
    exit $fail ;;
  build-loader) build_loader ;;
  loader-stubs) shift; box /smoke/rl/runeloader "$@" /game/System/Rune.exe ;;
  loader)
    shift
    rl_args=()
    while [ $# -gt 0 ] && [ "$1" != -- ]; do rl_args+=("$1"); shift; done
    [ "${1:-}" = -- ] && shift
    box /work/build/runeloader "${rl_args[@]}" /game/System/Rune.exe "$@" ;;
  run) shift; box "$@" ;;
  shell) run_in_arm bash ;;
  *) sed -n '2,20p' "$0"; exit 2 ;;
esac
