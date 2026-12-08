#!/usr/bin/env bash
# Runs a title in a throwaway container (any360-test, TITLE_LAUNCH=boot) on a remote Docker host over SSH, samples
# CPU, GPU and memory, and keeps the first guest fault with the lines before it. The host's play container is stopped
# for the run and started again afterwards.
#
#   nas-test.sh <label> <seconds> "<title args>"
#
# Environment: NAS_HOST (ssh alias, default nas), ANY360_ROOT (default /mnt/Main/any360), TITLE (default crackdown),
# TITLE_EXE (default = TITLE), PLAY_CONTAINER (default any360-$TITLE), OUT (local results folder, default ./nas-test-out).
set -uo pipefail

label="${1:?label}"
seconds="${2:?seconds}"
args="${3:?title args}"
host="${NAS_HOST:-nas}"
root="${ANY360_ROOT:-/mnt/Main/any360}"
title="${TITLE:-crackdown}"
exe="${TITLE_EXE:-$title}"
play="${PLAY_CONTAINER:-any360-$title}"
out="${OUT:-./nas-test-out}/$(date +%Y%m%d-%H%M%S)-$label"
mkdir -p "$out"

r() { ssh -o BatchMode=yes "$host" "$@"; }
d() { r "sudo -n docker $(printf '%q ' "$@")"; }
log() { printf '[nas-test %s] %s\n' "$(date +%T)" "$*" | tee -a "$out/summary.txt"; }

was_running=$(d inspect -f '{{.State.Running}}' "$play" 2>/dev/null || echo false)
[ "$was_running" = true ] && { log "stopping $play"; d stop -t 20 "$play" >/dev/null; }
restore() {
  d rm -f any360-test >/dev/null 2>&1
  [ "$was_running" = true ] && { log "starting $play again"; d start "$play" >/dev/null; }
}
trap restore EXIT

d run --rm --entrypoint sh -v "$root/titles/$title:/t" any360-stream:latest -c 'rm -rf /t/logs' >/dev/null
d rm -f any360-test >/dev/null 2>&1
log "label=$label seconds=$seconds args=$args"
d run -d --name any360-test --network host --shm-size 2g -m 4g --memory-swap 4g \
  --device /dev/dri --device /dev/uinput --device-cgroup-rule 'c 13:* rmw' \
  --group-add 44 --group-add 107 --group-add 105 \
  -e TITLE_NAME="$title" -e TITLE_EXE="$exe" -e TITLE_LAUNCH=boot -e TITLE_ARGS="$args" \
  -v "$root/titles/$title:/title" -v "$root/games/$title:/game:ro" \
  -v "$root/test/data/$title:/data" -v "$root/test/sunshine:/config" -v "$root/cache:/cache" \
  -v /dev/input:/dev/input -v /run/udev:/run/udev:ro \
  any360-stream:latest >/dev/null || { log "docker run failed"; exit 1; }

fault=""
start=$(date +%s)
while [ $(( $(date +%s) - start )) -lt "$seconds" ]; do
  sleep 30
  sample=$(r "f=\$(cat /sys/class/drm/card0/gt_act_freq_mhz); c=\$(awk '/MHz/{s+=\$4;n++}END{printf \"%d\",s/n}' /proc/cpuinfo); \
    t=\$(cat /sys/class/thermal/thermal_zone*/temp 2>/dev/null | sort -n | tail -1); \
    a=\$(awk '/MemAvailable/{printf \"%d\",\$2/1024}' /proc/meminfo); \
    n=\$(cat $root/titles/$title/logs/*.log 2>/dev/null | grep -c SAVE_CRASH); \
    echo \"gpu=\${f}MHz cpu=\${c}MHz temp=\$((t/1000))C host_avail=\${a}MiB faults=\$n\"")
  stats=$(d stats --no-stream --format '{{.CPUPerc}} {{.MemUsage}}' any360-test 2>/dev/null)
  running=$(d inspect -f '{{.State.Running}}' any360-test 2>/dev/null)
  log "t=$(( $(date +%s) - start ))s $sample container=[$stats] running=$running"
  if [[ "$sample" != *"faults=0"* ]]; then fault=1; break; fi
  [ "$running" = true ] || break
done

d run --rm --entrypoint sh -v "$root/titles/$title:/t:ro" any360-stream:latest -c '
  ls -l /t/logs
  echo "== version and GPU"; grep -h "Any360 0\.\|Any360: Vulkan device\|GPU binding" /t/logs/*.log | head -5
  echo "== first fault"; for f in $(ls -tr /t/logs/*.log); do grep -n -m1 -B40 SAVE_CRASH "$f" && break; done | cut -c1-300
  echo "== last lines"; tail -n 15 "$(ls -t /t/logs/*.log | head -1)" | cut -c1-300' > "$out/log-extract.txt" 2>&1
d exec any360-test sh -c 'export SWAYSOCK=$(ls /run/any360/sway-ipc.*.sock); swaymsg -t get_tree' 2>/dev/null \
  | grep -E '"(name|app_id)": "' | grep -v '"name": "\(root\|__i3\|__i3_scratch\|HEADLESS-1\|1\)"' > "$out/window.txt"
d logs any360-test > "$out/container.log" 2>&1
log "window: $(tr -s ' \n' ' ' < "$out/window.txt")"
[ -n "$fault" ] && log "RESULT: guest fault" || log "RESULT: no guest fault in ${seconds}s"
log "results in $out"
