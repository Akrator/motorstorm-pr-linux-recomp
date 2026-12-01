#!/bin/bash
# Headless race capture: boot the port without a window, drive the menus with
# PAD_FILE (Free Play, Kanaloa Bay, defaults, motorbike), and capture one race
# frame with RSX_ENGINE_FRAME_CHAIN once frames reach race size.
# usage: tools/race_capture.sh [label] [extra VAR=value ...]
#   e.g. tools/race_capture.sh subrect PS3RECOMP_ENG_FEEDBACK_SUBRECT=1
# TRACK=<n> picks the n-th track to the right of the default on the settings screen.
# PROFILE_STACKS=1 (in the caller's environment) runs the game under gdb with
# (PROFILE_STACKS=race samples 20-40 s into the race instead of the loading)
# tools/stack_sampler.py and samples every thread's stack during the race
# loading screen into <dir>/stacks.txt. <dir>/timing.txt gets the loading time
# (vehicle confirmed -> first race-sized frame), with 1 s resolution.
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
launcher=()
if [ -n "${PROFILE_STACKS:-}" ]; then
    launcher=(gdb -q -batch -x "$PWD/tools/stack_sampler.py" --args)
fi
# PROFILE_PERF=1 runs the game under perf (user space only, so it works with
# perf_event_paranoid=2; plain cpu-clock:u, since -F and -g fail to open
# here), paused, and records PROFILE_PERF_SECONDS (default
# 20) of racing, starting PROFILE_PERF_AFTER (default 20) s after the first
# race-sized frame, into <dir>/perf.data. Read it with perf report -i.
perf_on=0
if [ -n "${PROFILE_PERF:-}" ]; then
    mkfifo "$out/perf.ctl" "$out/perf.ack"
    launcher=(perf record -e cpu-clock:u --delay=-1 --control "fifo:$out/perf.ctl,$out/perf.ack" -o "$out/perf.data" --)
    perf_on=1
fi
# Keep the control fifo open for writing for the whole run (perf blocks on
# open otherwise); opened after the game starts, below.
env "PS3_DEV_FLASH=$HOME/.config/rpcs3/dev_flash" "PS3_VFS_ROOT=$PWD/disc" \
    "STACK_SAMPLER_FLAG=$out/sample.on" "STACK_SAMPLER_OUT=$out/stacks.txt" \
    SDL_AUDIODRIVER=dummy \
    PS3RECOMP_VK_GUEST_PROGRAMS=1 \
    "PS3RECOMP_VK_DUMP=$out/live.ppm" PS3RECOMP_VK_DUMP_EVERY=30 \
    "PAD_FILE=$out/pad.txt" \
    "RSX_ENGINE_FRAME_CHAIN=$out" RSX_ENGINE_FRAME_CHAIN_MINDRAWS=800 RSX_ENGINE_FRAME_CHAIN_SKIP=150 \
    RSX_ENGINE_FRAME_CHAIN_DRAWS=6500 RSX_ENGINE_FRAME_CHAIN_STEP=8 RSX_ENGINE_FRAME_CHAIN_PER_DRAW=0 \
    PS3RECOMP_ENG_WRITEBACK_SMALL=4096 \
    "RSX_ENGINE_SHADER_DUMP=$out/shaders" \
    "$@" \
    timeout --kill-after=5s 1800s "${launcher[@]}" ./port/build/MyGameRecomp "$PWD/game/EBOOT.ELF" > "$out/boot.log" 2>&1 &
game=$!
if [ $perf_on -eq 1 ]; then exec 7>"$out/perf.ctl" 8<"$out/perf.ack"; fi
perf_state=0   # 0 waiting, 1 recording, 2 done
# The menu clock starts when the game itself prints, not at launch (gdb, or a
# slow disk, delays the first frame by a varying amount).
for _ in $(seq 1 180); do
    grep -q "ps3recomp game runner" "$out/boot.log" 2>/dev/null && break
    kill -0 $game 2>/dev/null || break
    sleep 1
done
press() { echo "$1 ${2:-}" > "$out/pad.txt"; }
# seconds since start : button (CROSS 0x4000, DOWN 0x0040 held 4 reports)
# intro skip, Zeitfahren, Freies Spiel, settings, opponents, motorbike. Gaps are
# wide because a press during a menu transition is lost and the path drifts.
script=( "25:0x4000" "40:0x0040:4" "48:0x4000" "60:0x0040:4" "68:0x4000" )
# TRACK=<n> (in the caller's environment): on the Free Play settings screen,
# move to the track row (DOWN) and step n tracks to the right (RIGHT 0x0020)
# before confirming. 0 or unset keeps the default track (Kanaloa Bay). The
# screen after the last step is saved as steps/NN_before_0x4000.ppm, which
# names the track the run raced.
track=${TRACK:-0}
if [ "$track" -gt 0 ] 2>/dev/null; then
    script+=( "76:0x0040:4" )
    t=78
    for _ in $(seq 1 "$track"); do script+=( "$t:0x0020:4" ); t=$((t + 2)); done
    t=$((t + 4))
    script+=( "$t:0x4000" "$((t + 12)):0x4000" "$((t + 24)):0x4000" )
else
    script+=( "80:0x4000" "92:0x4000" "104:0x4000" )
fi
# MENU_SCALE=<percent> (caller's environment, default 100) stretches every press
# time: with the game's own frame pacing on (GCM_SEMA_ACQUIRE=1 ...) the intro
# and menus run at their real speed and the default times land too early.
scale=${MENU_SCALE:-100}
if [ "$scale" != 100 ]; then
    for k in "${!script[@]}"; do
        IFS=: read -r at mask hold <<< "${script[$k]}"
        script[$k]="$(( at * scale / 100 )):$mask${hold:+:$hold}"
    done
fi
mkdir -p "$out/steps"
t0=$(date +%s); i=0; status=1; load_start=0; load_end=0
while kill -0 $game 2>/dev/null; do
    now=$(( $(date +%s) - t0 ))
    if [ $i -lt ${#script[@]} ]; then
        IFS=: read -r at mask hold <<< "${script[$i]}"
        if [ $now -ge $at ]; then
            cp "$out/live.ppm" "$out/steps/$(printf %02d $i)_before_${mask}.ppm" 2>/dev/null
            press "$mask" "${hold:-}"; i=$((i+1))
            if [ $i -eq ${#script[@]} ]; then          # vehicle confirmed: the race loads
                load_start=$(date +%s); [ "${PROFILE_STACKS:-}" = race ] || : > "$out/sample.on"
            fi
        fi
    elif [ $((now % 15)) -eq 0 ]; then
        press 0x4000      # skip the fly-by; boost in the race
    fi
    if [ $load_start -gt 0 ] && [ $load_end -eq 0 ] && grep -q "frame chain: first frame of" "$out/boot.log"; then
        load_end=$(date +%s); rm -f "$out/sample.on"
        echo "race loading: $((load_end - load_start)) s (vehicle confirmed -> first race-sized frame)" > "$out/timing.txt"
    fi
    if [ $perf_on -eq 1 ] && [ $load_end -gt 0 ]; then
        since=$(( $(date +%s) - load_end ))
        if [ $perf_state -eq 0 ] && [ $since -ge ${PROFILE_PERF_AFTER:-20} ]; then
            echo enable >&7; read -r -t 5 _ <&8; perf_state=1; perf_t0=$(date +%s)
            cp -p "$out/live.ppm" "$out/window_start.ppm" 2>/dev/null   # game speed: HUD timer vs wall time
            echo "perf: recording from $since s into the race" >> "$out/timing.txt"
        elif [ $perf_state -eq 1 ] && [ $(( $(date +%s) - perf_t0 )) -ge ${PROFILE_PERF_SECONDS:-20} ]; then
            echo disable >&7; read -r -t 5 _ <&8; perf_state=2
            cp -p "$out/live.ppm" "$out/window_end.ppm" 2>/dev/null
            echo "window: $(( $(date +%s) - perf_t0 )) s wall between window_start.ppm and window_end.ppm" >> "$out/timing.txt"
            # Exact: the two frames' own write times (cp -p keeps them; live.ppm is
            # rewritten every 30 frames, so the copy time can be a second off).
            ws=$(LC_ALL=C stat -c %.3Y "$out/window_start.ppm" 2>/dev/null); we=$(LC_ALL=C stat -c %.3Y "$out/window_end.ppm" 2>/dev/null)
            [ -n "$ws" ] && [ -n "$we" ] && \
                echo "window frames: $(awk -v a="$ws" -v b="$we" 'BEGIN{printf "%.3f", b-a}') s wall between their writes" >> "$out/timing.txt"
            echo "perf: recorded ${PROFILE_PERF_SECONDS:-20} s" >> "$out/timing.txt"
            status=0; break       # a profile run ends here; no frame capture needed
        fi
    fi
    # PROFILE_STACKS=race: sample stacks from 20 s to 40 s into the race (racing,
    # after the countdown), then end the run.
    if [ "${PROFILE_STACKS:-}" = race ] && [ $load_end -gt 0 ]; then
        since=$(( $(date +%s) - load_end ))
        if [ $since -ge 20 ] && [ ! -f "$out/sample.on" ] && [ ! -f "$out/sample.done" ]; then
            : > "$out/sample.on"
        elif [ $since -ge 40 ] && [ -f "$out/sample.on" ]; then
            rm -f "$out/sample.on"; : > "$out/sample.done"; sleep 3; status=0; break
        fi
    fi
    if grep -q "frame chain: frame .* written" "$out/boot.log"; then status=0; break; fi
    if grep -q "frame chain: cannot write" "$out/boot.log"; then break; fi
    [ $now -gt 1780 ] && break
    sleep 1
done
cp "$out/live.ppm" "$out/last_live.ppm" 2>/dev/null
rm -f "$out/sample.on"
# Only the game this script started: a MyGameRecomp below $game (directly, or
# under gdb).
child=""
for p in $(pgrep -x MyGameRecomp); do
    a=$p
    while [ -n "$a" ] && [ "$a" -gt 1 ]; do
        a=$(ps -o ppid= -p "$a" | tr -d ' ')
        [ "$a" = "$game" ] && { child="$child $p"; break; }
    done
done
kill $game $child 2>/dev/null; sleep 3
[ -n "$child" ] && kill -9 $child 2>/dev/null; wait $game 2>/dev/null
[ -f "$out/timing.txt" ] && cat "$out/timing.txt" >&2
rm -f "$out/live.ppm"
grep "frame chain" "$out/boot.log" >&2
echo "$out"
exit $status
