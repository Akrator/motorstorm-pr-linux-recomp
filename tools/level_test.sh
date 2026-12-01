#!/bin/bash
# Race every track headless and summarise: loading time, racing frame rate,
# errors, the track the menu selected and the last race frame.
# usage: tools/level_test.sh [tracks=16] [extra VAR=value ...]
#   e.g. tools/level_test.sh 16 PS3RECOMP_VK_ASYNC_FLUSH=1
#   (paced runs: MENU_SCALE=130 tools/level_test.sh ..., see race_capture.sh)
# Each track is one tools/race_capture.sh run with TRACK=<n> (n tracks to the
# right of the default, Kanaloa Bay, on the Free Play settings screen) that
# records 20 s of racing and ends. Tracks the save has not unlocked may be
# skipped or wrap around in the menu: the selection screenshots show which
# track each run actually raced. Output: runs/levels-<stamp>/summary.tsv and
# sheet.png (selection | last race frame, one row per track).
set -u
cd "$(dirname "$0")/.." || exit 2
n=${1:-16}; shift || true
out=$(mktemp -d "$PWD/runs/levels-$(date +%Y%m%d-%H%M)-XXXX")
printf "track\trun\tloading_s\tracing_fps_mean\tracing_fps_min\terrors\n" > "$out/summary.tsv"
rows=()
for t in $(seq 0 $((n - 1))); do
    if pgrep -x MyGameRecomp >/dev/null; then echo "a MyGameRecomp is running; stopping the level test" >&2; break; fi
    run=$(TRACK=$t PROFILE_PERF=1 tools/race_capture.sh "level$t" PS3RECOMP_VK_FPS=1 \
          RSX_ENGINE_FRAME_CHAIN_SKIP=100000 "$@" 2>/dev/null | tail -1)
    [ -d "$run" ] || { printf "%s\t-\t-\t-\t-\tno run\n" "$t" >> "$out/summary.tsv"; continue; }
    load=$(grep -o 'race loading: [0-9]* s' "$run/timing.txt" 2>/dev/null | grep -o '[0-9]*' || echo "-")
    fps=$(awk '/frame chain: first frame/{r=1} r&&/\[RSX FPS\]/{match($0,/guest=[0-9.]+/); v[++k]=substr($0,RSTART+6,RLENGTH-6)}
              END{s=0;c=0;mn=999; for(i=21;i<=k&&i<=41;i++){s+=v[i];c++; if(v[i]+0<mn)mn=v[i]+0}
                  if(c) printf "%.1f\t%.1f", s/c, mn; else printf "-\t-"}' "$run/boot.log")
    errs=$(grep -ciE 'VK_ERROR|device lost|object table full|Speicherauszug|core dumped' "$run/boot.log")
    printf "%s\t%s\t%s\t%s\t%s\n" "$t" "$(basename "$run")" "$load" "$fps" "$errs" >> "$out/summary.tsv"
    # The settings screen just before the confirming Cross names the track.
    sel=$(ls "$run"/steps/*_before_0x4000.ppm 2>/dev/null | tail -3 | head -1)
    row="$out/row$t.png"
    if [ -n "$sel" ] && [ -f "$run/last_live.ppm" ]; then
        magick "$sel" -resize 480x270 \( "$run/last_live.ppm" -resize 480x270 \) +append \
               -gravity NorthWest -pointsize 22 -fill yellow -annotate +6+4 "TRACK=$t" "$row" 2>/dev/null && rows+=("$row")
    fi
done
[ ${#rows[@]} -gt 0 ] && magick "${rows[@]}" -append "$out/sheet.png" 2>/dev/null
column -t -s $'\t' "$out/summary.tsv"
echo "$out"
