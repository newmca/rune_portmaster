#!/bin/bash
# Cross-builds box64 (ARM64 dynarec, Box32) for the aarch64 handhelds in a
# podman container and checks the result. Inputs are pinned below; see
# BUILD.md for the settings and why.
#   source/box64/build.sh            # from anywhere
# Output: build/box64/box64 (stripped copy, shipped as ports/runeclassic/box64/box64)
#         build/box64/box64.debug  (unstripped, for gdb/backtraces)
# Environment: JOBS (default 6, the maximum for this machine), BOX64_MEMORY (6g).
set -euo pipefail

TAG=v0.4.4
COMMIT=2f130fab1d6e1a4ee8a71dc60cfdfcc839ad192a
CMAKE_VER=3.31.6
CMAKE_SHA256=5a1133ff103c71eb5120e2cc3de922733e7d8a26a98ae716397e8676adb367bf
CMAKE_URL=https://github.com/Kitware/CMake/releases/download/v$CMAKE_VER/cmake-$CMAKE_VER-linux-x86_64.tar.gz
IMAGE=localhost/box64-build:focal
MAX_GLIBC=2.34          # muOS ships glibc >= 2.34; the focal toolchain gives 2.31

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$root/build/box64
jobs=${JOBS:-6}
[ "$jobs" -le 6 ] || jobs=6
mkdir -p "$out/downloads"

# Source: a shallow clone of the pinned tag, verified by commit.
src=$out/src/box64
if [ ! -d "$src/.git" ]; then
  mkdir -p "$out/src"
  git clone --quiet --depth 1 --branch "$TAG" https://github.com/ptitSeb/box64 "$src"
fi
[ "$(git -C "$src" rev-parse HEAD)" = "$COMMIT" ] || { echo "box64 checkout is not $TAG ($COMMIT)" >&2; exit 1; }
git -C "$src" diff --quiet || { echo "box64 checkout has local changes" >&2; exit 1; }
# The build regenerates the wrapper sources inside the tree, so it builds from a
# fresh export of the commit (git archive), never from the checkout itself.
rm -rf "$out/work" "$out/obj"
mkdir -p "$out/work" "$out/obj"
git -C "$src" archive "$COMMIT" | tar -x -C "$out/work"

# CMake: box64 needs 3.19, Ubuntu 20.04 has 3.16.
tgz=$out/downloads/cmake-$CMAKE_VER-linux-x86_64.tar.gz
[ -f "$tgz" ] || curl -fsSL -o "$tgz" "$CMAKE_URL"
echo "$CMAKE_SHA256  $tgz" | sha256sum -c --quiet
[ -x "$out/cmake-$CMAKE_VER-linux-x86_64/bin/cmake" ] || tar -C "$out" -xzf "$tgz"

# Image: built once from the Containerfile, never rebuilt implicitly.
if ! podman image exists "$IMAGE"; then
  podman build -t "$IMAGE" -f "$here/../containers/box64-build.Containerfile" "$here/../containers"
fi

# Configuration, one place:
#  ARM64=ON            generic aarch64 target (no -mcpu: the dynarec checks the
#                      CPU features at run time)
#  ARM_DYNAREC=ON      the aarch64 JIT; the interpreter alone is far too slow
#  BOX32=ON            run 32-bit x86 ELF programs (runeloader is one)
#  BOX32_BINFMT=OFF    no binfmt_misc on handhelds; the launcher runs box64 itself
#  RelWithDebInfo      -O2 -g; the debug info is stripped into box64.debug below
#  -mtune=cortex-a53   schedule box64's own code for the H700's cores
# SAVE_MEM stays off: it trades dynarec speed for memory, and the game needs the speed.
# SOURCE_DATE_EPOCH pins __DATE__/__TIME__ (the only difference between two
# builds otherwise), so the same inputs give the same sha256.
epoch=$(git -C "$src" log -1 --format=%ct "$COMMIT")
podman run --rm --memory "${BOX64_MEMORY:-6g}" -e SOURCE_DATE_EPOCH="$epoch" \
  -v "$out/work:/src:z" -v "$out/obj:/obj:z" -v "$out/cmake-$CMAKE_VER-linux-x86_64:/opt/cmake:ro,z" \
  -w /obj "$IMAGE" bash -euo pipefail -c "
    export PATH=/opt/cmake/bin:\$PATH
    cmake -S /src -B /obj -G Ninja \
      -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
      -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
      -DCMAKE_ASM_COMPILER=aarch64-linux-gnu-gcc \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DARM64=ON -DARM_DYNAREC=ON -DBOX32=ON -DBOX32_BINFMT=OFF \
      -DNOGIT=ON -DCMAKE_C_FLAGS=-mtune=cortex-a53 -DCMAKE_ASM_FLAGS=-mtune=cortex-a53
    ninja -j$jobs
  "

cp "$out/obj/box64" "$out/box64.debug"
podman run --rm -v "$out:/out:z" "$IMAGE" aarch64-linux-gnu-strip -o /out/box64 /out/box64.debug

# Checks: aarch64, no glibc symbol newer than MAX_GLIBC, needed libraries.
podman run --rm -v "$out:/out:ro,z" "$IMAGE" bash -euo pipefail -c "
  file /out/box64
  echo 'NEEDED:'; aarch64-linux-gnu-objdump -p /out/box64 | grep NEEDED
  newest=\$(aarch64-linux-gnu-objdump -T /out/box64 | grep -o 'GLIBC_[0-9.]*' | sed s/GLIBC_// | sort -Vu | tail -1)
  echo \"newest GLIBC symbol version: \$newest\"
  [ \"\$(printf '%s\n%s\n' \"\$newest\" $MAX_GLIBC | sort -V | tail -1)\" = $MAX_GLIBC ]
"
echo "sha256 $(sha256sum "$out/box64" | cut -d' ' -f1)  $out/box64"
echo "sha256 $(sha256sum "$out/box64.debug" | cut -d' ' -f1)  $out/box64.debug"
