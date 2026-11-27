#!/bin/bash

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

source "$controlfolder/control.txt"
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
get_controls

GAMEDIR=/$directory/ports/runeclassic
DATADIR="$GAMEDIR/gamedata"
CONFDIR="$GAMEDIR/conf"

cd "$GAMEDIR"
> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

# The game is the user's own Steam copy of Rune Classic.
if [ ! -f "$DATADIR/System/Rune.exe" ] || [ ! -f "$DATADIR/System/Engine.dll" ] ||
   [ ! -f "$DATADIR/System/Core.u" ] || [ ! -d "$DATADIR/Maps" ]; then
  pm_message "Rune Classic is not installed. Copy the contents of the Steam install folder (the one that holds System, Maps and Textures) into ports/runeclassic/gamedata/."
  sleep 5
  exit 1
fi

# Keep the settings out of the game folder: conf/ holds the ini files, which
# are bound over the ones the game reads and writes.
mkdir -p "$CONFDIR"
[ -f "$CONFDIR/Rune.ini" ] || cp "$GAMEDIR/config/Rune.ini" "$CONFDIR/Rune.ini"
[ -f "$CONFDIR/User.ini" ] || cp "$GAMEDIR/config/User.ini" "$CONFDIR/User.ini"

# The ini files have CRLF line endings; [0-9]* leaves the \r alone.
sed -i -E \
  -e "s/^(WindowedViewportX|FullscreenViewportX)=[0-9]*/\1=${DISPLAY_WIDTH}/" \
  -e "s/^(WindowedViewportY|FullscreenViewportY)=[0-9]*/\1=${DISPLAY_HEIGHT}/" \
  "$CONFDIR/Rune.ini"

# The renderer: Direct3D (runeloader's DirectDraw/Direct3D 7 on GLES 2) by
# default; an empty file named "softdrv" next to this port's files selects
# the game's software renderer instead, which draws a window the size of the
# screen through GDI. Both lines exist in the file, one commented out with '.
if [ -f "$GAMEDIR/softdrv" ]; then
  sed -i -E \
    -e "s/^GameRenderDevice=D3DDrv\.D3DRenderDevice/'GameRenderDevice=D3DDrv.D3DRenderDevice/" \
    -e "s/^'GameRenderDevice=SoftDrv\.SoftwareRenderDevice/GameRenderDevice=SoftDrv.SoftwareRenderDevice/" \
    -e "s/^StartupFullscreen=(True|False)/StartupFullscreen=False/" \
    -e "s/^UseDirectDraw=(True|False)/UseDirectDraw=False/" \
    "$CONFDIR/Rune.ini"
else
  sed -i -E \
    -e "s/^GameRenderDevice=SoftDrv\.SoftwareRenderDevice/'GameRenderDevice=SoftDrv.SoftwareRenderDevice/" \
    -e "s/^'GameRenderDevice=D3DDrv\.D3DRenderDevice/GameRenderDevice=D3DDrv.D3DRenderDevice/" \
    -e "s/^StartupFullscreen=(True|False)/StartupFullscreen=True/" \
    -e "s/^UseDirectDraw=(True|False)/UseDirectDraw=True/" \
    "$CONFDIR/Rune.ini"
fi

bind_files "$DATADIR/System/Rune.ini" "$CONFDIR/Rune.ini"
bind_files "$DATADIR/System/User.ini" "$CONFDIR/User.ini"

# runeloader is a 32-bit x86 program; box64's Box32 mode runs it on the
# firmware's own aarch64 libc, SDL2 and EGL/GLES2. It links no other library,
# so no x86 libraries are shipped. Calls into libopenal.so.1 are forwarded to
# a native library too, which the dynamic linker finds through
# LD_LIBRARY_PATH: the bundled OpenAL Soft and its dependencies in
# libs.aarch64 (the firmware may have none).
export LD_LIBRARY_PATH="$GAMEDIR/libs.aarch64:$LD_LIBRARY_PATH"
export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"

# box64. Values follow box64's docs/USAGE.md (v0.4.4), chosen for speed
# without giving up what PE code written for Windows relies on.
export BOX64_LOG=0
export BOX64_NOBANNER=1
# Build the dynarec blocks as large as possible, for all kinds of memory:
# the game's code lives in memory runeloader mapped, not in an ELF, and the
# default (2) only enlarges blocks of ELF code. Wine uses 3 for the same reason.
export BOX64_DYNAREC_BIGBLOCK=3
# Memory barriers on stores, so that threads see each other's writes in the
# x86 order the game's locking code assumes (audio, streaming, the Steam
# stand-in), at a small cost. 0 is box64's default and faster, but ARM may
# then reorder the writes of threaded code.
export BOX64_DYNAREC_STRONGMEM=1
# Keep the flags where CALL/RET need them and optimise CALL/RET (2 also
# handles returns into code that was rewritten): the default values, set here
# so a box64rc file on the firmware cannot change them. SAFEFLAGS=0 is faster
# but treats CALL/RET as never needing flags, which compiled code is not
# guaranteed to honour.
export BOX64_DYNAREC_SAFEFLAGS=1
export BOX64_DYNAREC_CALLRET=2
# MSVC code runs the x87 in 53-bit (double) precision and keeps
# intermediates on its stack; box64's default of using single precision
# where it thinks it can is a risk for physics and animation, for little gain.
export BOX64_DYNAREC_X87DOUBLE=1
# An x86 divide by zero faults, an ARM one yields 0. The game's exception
# handlers (SEH) expect the fault, runeloader turns it into
# STATUS_INTEGER_DIVIDE_BY_ZERO.
export BOX64_DYNAREC_DIV0=1

# An empty file named "debug" next to this port's files makes runeloader's
# log (log.txt) detailed: per-frame renderer statistics, every DLL load.
[ -f "$GAMEDIR/debug" ] && export RL_LOG=debug

chmod +x "$GAMEDIR/box64/box64" "$GAMEDIR/bin/runeloader"

# The kernel truncates process names to 15 characters, and box64 renames its
# process to the program it runs ("runeloader"), which is what gptokeyb2
# quits by.
$GPTOKEYB2 "runeloader" -c "$GAMEDIR/runeclassic.gptk" > /dev/null 2>&1 &
pm_platform_helper "$GAMEDIR/box64/box64" > /dev/null

"$GAMEDIR/box64/box64" "$GAMEDIR/bin/runeloader" "$DATADIR/System/Rune.exe"

pm_finish
