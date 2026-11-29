#!/bin/bash
# Start the port in a window to play or check it on screen.
# usage: tools/play.sh [VAR=value ...]
#   e.g. tools/play.sh PS3RECOMP_FONT_EM_SCALE=1 PS3RECOMP_RES_SCALE=2
# Patches 0015-0021 and 0023 are on by default in the runner; extra options
# (opt-in fixes still being checked) are passed as VAR=value arguments.
set -u
cd "$(dirname "$0")/.." || exit 2
if pgrep -x MyGameRecomp >/dev/null; then echo "a MyGameRecomp process is already running" >&2; exit 2; fi
exec env "PS3_DEV_FLASH=$HOME/.config/rpcs3/dev_flash" "PS3_VFS_ROOT=$PWD/disc" \
    PS3RECOMP_VK_GUEST_PROGRAMS=1 PS3RECOMP_VK_WINDOW=1 \
    "$@" \
    ./port/build/MyGameRecomp "$PWD/game/EBOOT.ELF"
