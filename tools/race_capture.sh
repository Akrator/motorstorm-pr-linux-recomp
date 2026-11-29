#!/bin/bash
# Headless race capture: boot the port without a window, drive the menus with
# PAD_FILE (Free Play, Kanaloa Bay, defaults, motorbike), and capture one race
# frame with RSX_ENGINE_FRAME_CHAIN once frames reach race size.
# usage: tools/race_capture.sh [label] [extra VAR=value ...]
#   e.g. tools/race_capture.sh subrect PS3RECOMP_ENG_FEEDBACK_SUBRECT=1
# Prints the evidence directory on the last line. Exit 0 = frame captured.
set -u
cd "$(dirname "$0")/.." || exit 2
label=${1:-baseline}; shift || true
if pgrep -x MyGameRecomp >/dev/null; then echo "a MyGameRecomp process is already running" >&2; exit 2; fi
out=$(mktemp -d "$PWD/runs/race-chain-$label-XXXXXXXX")
mkdir -p "$out/shaders"; : > "$out/pad.txt"
# Silent: SDL's dummy audio driver still consumes the stream in real time, so
# the title's audio pacing is unchanged (unlike PS3_NO_AUDIO, which sends it
# down its no-audio path). Pass SDL_AUDIODRIVER=<driver> to hear it.
env "PS3_DEV_FLASH=$HOME/.config/rpcs3/dev_flash" "PS3_VFS_ROOT=$PWD/disc" \
    SDL_AUDIODRIVER=dummy \
    PS3RECOMP_VK_GUEST_PROGRAMS=1 \
    "PS3RECOMP_VK_DUMP=$out/live.ppm" PS3RECOMP_VK_DUMP_EVERY=30 \
    "PAD_FILE=$out/pad.txt" \
    "RSX_ENGINE_FRAME_CHAIN=$out" RSX_ENGINE_FRAME_CHAIN_MINDRAWS=800 RSX_ENGINE_FRAME_CHAIN_SKIP=150 \
    RSX_ENGINE_FRAME_CHAIN_DRAWS=6500 RSX_ENGINE_FRAME_CHAIN_STEP=8 RSX_ENGINE_FRAME_CHAIN_PER_DRAW=0 \
    PS3RECOMP_ENG_WRITEBACK_SMALL=4096 \
    "RSX_ENGINE_SHADER_DUMP=$out/shaders" \
    "$@" \
    timeout --kill-after=5s 1800s ./port/build/MyGameRecomp "$PWD/game/EBOOT.ELF" > "$out/boot.log" 2>&1 &
game=$!
press() { echo "$1 ${2:-}" > "$out/pad.txt"; }
# seconds since start : button (CROSS 0x4000, DOWN 0x0040 held 4 reports)
# intro skip, Zeitfahren, Freies Spiel, settings, opponents, motorbike. Gaps are
# wide because a press during a menu transition is lost and the path drifts.
script=( "25:0x4000" "40:0x0040:4" "48:0x4000" "60:0x0040:4" "68:0x4000" "80:0x4000" "92:0x4000" "104:0x4000" )
mkdir -p "$out/steps"
t0=$(date +%s); i=0; status=1
while kill -0 $game 2>/dev/null; do
    now=$(( $(date +%s) - t0 ))
    if [ $i -lt ${#script[@]} ]; then
        IFS=: read -r at mask hold <<< "${script[$i]}"
        if [ $now -ge $at ]; then
            cp "$out/live.ppm" "$out/steps/$(printf %02d $i)_before_${mask}.ppm" 2>/dev/null
            press "$mask" "${hold:-}"; i=$((i+1))
        fi
    elif [ $((now % 15)) -eq 0 ]; then
        press 0x4000      # skip the fly-by; boost in the race
    fi
    if grep -q "frame chain: frame .* written" "$out/boot.log"; then status=0; break; fi
    if grep -q "frame chain: cannot write" "$out/boot.log"; then break; fi
    [ $now -gt 1780 ] && break
    sleep 1
done
cp "$out/live.ppm" "$out/last_live.ppm" 2>/dev/null
child=$(pgrep -P $game -x MyGameRecomp)       # only the process this script started
kill $game $child 2>/dev/null; sleep 3
[ -n "$child" ] && kill -9 $child 2>/dev/null; wait $game 2>/dev/null
rm -f "$out/live.ppm"
grep "frame chain" "$out/boot.log" >&2
echo "$out"
exit $status
