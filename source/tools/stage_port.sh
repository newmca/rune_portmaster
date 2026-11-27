#!/bin/bash
# Copies the three built pieces into the port directory runeclassic/, and
# with --zip packs the PortMaster package (build/runeclassic.zip, same
# layout as the other ports: launcher, port.json, gameinfo.xml, README.md and
# runeclassic/ at the top; the game files are not part of it).
#   source/tools/stage_port.sh [--zip]
# Inputs (each built by its own script, see the README's "Compile" section):
#   build/box64/box64               source/box64/build.sh
#   build/libs.aarch64/*.so*        source/tools/fetch_openal.sh
#   source/runeloader/build/runeloader   ./rl.sh make -j4 in source/runeloader
# runeloader is stripped here (in the i386 container, whose binutils know the
# format); the debug build stays in source/runeloader/build/.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
port=$root/runeclassic
i386_image=${RL_IMAGE:-localhost/runeloader-i386:bookworm}

need() { [ -f "$1" ] || { echo "missing $1: $2" >&2; exit 1; }; }
need "$root/build/box64/box64" "run source/box64/build.sh"
need "$root/build/libs.aarch64/libopenal.so.1" "run source/tools/fetch_openal.sh"
need "$root/source/runeloader/build/runeloader" "run ./rl.sh make -j4 in source/runeloader"

mkdir -p "$port/box64" "$port/bin" "$port/libs.aarch64"
install -m 755 "$root/build/box64/box64" "$port/box64/box64"
install -m 644 "$root"/build/libs.aarch64/*.so* "$port/libs.aarch64/"
podman run --rm --arch 386 -v "$root/source/runeloader/build:/in:ro,z" -v "$port/bin:/out:z" "$i386_image" \
  strip -o /out/runeloader /in/runeloader
chmod 755 "$port/bin/runeloader"
(cd "$port" && sha256sum box64/box64 bin/runeloader libs.aarch64/*)

if [ "${1:-}" = --zip ]; then
  out=$root/build/runeclassic.zip
  rm -f "$out"
  (cd "$root" && python3 -I - "$out" <<'PY'
import os, sys, zipfile
items = ["Rune Classic.sh", "port.json", "gameinfo.xml", "README.md"]
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    for p in items:
        z.write(p)
    for d, _, files in sorted(os.walk("runeclassic")):
        for f in sorted(files):
            if f.startswith("."):
                continue
            z.write(os.path.join(d, f))
PY
  )
  ls -l "$out"
fi
