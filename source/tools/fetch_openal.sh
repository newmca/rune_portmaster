#!/bin/bash
# Fetches OpenAL Soft and its non-glibc dependencies for aarch64 from
# Ubuntu 20.04 (focal), the same glibc baseline as the box64 build, and stages
# them in build/libs.aarch64/. muOS and other firmwares may not ship
# libopenal.so.1 (nor libsndio, which focal's build links against); box64
# forwards the i386 runeloader's OpenAL calls to the aarch64 library found
# through LD_LIBRARY_PATH (runeclassic/libs.aarch64/).
#   source/tools/fetch_openal.sh
# Output in build/libs.aarch64/: libopenal.so.1, libsndio.so.7.0 and libbsd.so.0
# (real files, named after their SONAMEs) and COPYING.<package>.txt.
# libasound.so.2 is the firmware's. Package hashes are pinned below.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$root/build/libs.aarch64
rm -rf "$out"
mkdir -p "$out"

# package version deb-sha256 library (path in the package)
PACKAGES=(
  "libopenal1 1:1.19.1-1 8d3018e6752cecb94cf284f8ce236ae62d591f5f1ccafe967bd29020d3794619 libopenal.so.1"
  "libsndio7.0 1.5.0-3 19906f9fe8f30e205e7f0554cb0f7aec928eb4411cb78419866aad01e636d6f1 libsndio.so.7.0"
  "libbsd0 0.10.0-1 0486962198502bfd808a4645d453d3d9ee0916c29c4217355b61a3d206d77f4a libbsd.so.0"
)

script=$(
  for p in "${PACKAGES[@]}"; do
    read -r pkg ver sha lib <<<"$p"
    echo "get $pkg $ver $sha $lib"
  done
)

podman run --rm -v "$out:/out:z" docker.io/library/ubuntu:20.04 bash -euo pipefail -c '
  export DEBIAN_FRONTEND=noninteractive
  dpkg --add-architecture arm64
  sed -i "s/^deb http/deb [arch=amd64] http/g" /etc/apt/sources.list
  printf "%s\n" \
    "deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports focal main universe" \
    "deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports focal-updates main universe" \
    "deb [arch=arm64] http://ports.ubuntu.com/ubuntu-ports focal-security main universe" \
    > /etc/apt/sources.list.d/arm64.list
  apt-get update -qq >/dev/null
  mkdir /dl && cd /dl && chown _apt /dl
  get() {
    local pkg=$1 ver=$2 sha=$3 lib=$4
    apt-get download -qq "$pkg:arm64=$ver" 2>/dev/null
    local deb; deb=$(ls ${pkg}_*.deb)
    echo "$pkg $ver: $deb sha256 $(sha256sum "$deb" | cut -d" " -f1)"
    [ "$sha" = PIN ] || echo "$sha  $deb" | sha256sum -c --quiet -
    rm -rf x && dpkg-deb -x "$deb" x
    cp -L "$(find x -name "$lib" | head -1)" "/out/$lib"
    cp "x/usr/share/doc/$pkg/copyright" "/out/COPYING.$pkg.txt"
  }
  '"$script"'
' 2>&1 | grep -v "^W:"
for f in "$out"/*.so*; do
  echo "$(sha256sum "$f" | cut -d' ' -f1)  $(basename "$f")"
done
