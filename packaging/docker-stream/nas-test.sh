#!/usr/bin/env bash
# One test cycle of a title on a remote Docker host over SSH: optionally deploys a Linux build tarball, runs the title
# in a throwaway container (any360-test, TITLE_LAUNCH=boot, no client needed) for a fixed time, samples the machine,
# then copies the title's logs back and extracts the frame-rate lines, the version, the GPU in use, the first guest
# fault and the window's title. The host's play container is stopped for the run and started again afterwards.
#
#   nas-test.sh [--deploy <build.tar>] <label> <seconds> "<title args>"
#
# <build.tar>: the files of the title's Linux build folder at its root (executable, .so files, toml, assets...).
# Environment: NAS_HOST (ssh alias, default nas), ANY360_ROOT (default /mnt/Main/any360), TITLE (default crackdown),
# TITLE_EXE (default = TITLE), PLAY_CONTAINER (default any360-$TITLE), OUT (local results folder, default
# ./nas-test-out), SAMPLE (seconds between samples, default 30), STOP_ON_FAULT (default 1: stop 20 s after the first
# guest fault).
#
# Output in OUT/<date>-<label>/: summary.txt (samples: GPU busy and frequency, CPU % per core, temperature, throttle
# reasons, memory), fps.txt, runs.txt (the "=== <label> (<log>)" line tools/frame_lows.py reads), logs/ (the title's
# logs), log-extract.txt, window.txt, container.log.
set -uo pipefail

deploy=""
if [ "${1:-}" = --deploy ]; then deploy="${2:?build tarball}"; shift 2; fi
label="${1:?label}"
seconds="${2:?seconds}"
args="${3:?title args}"
host="${NAS_HOST:-nas}"
root="${ANY360_ROOT:-/mnt/Main/any360}"
title="${TITLE:-crackdown}"
exe="${TITLE_EXE:-$title}"
play="${PLAY_CONTAINER:-any360-$title}"
sample_every="${SAMPLE:-30}"
out="${OUT:-./nas-test-out}/$(date +%Y%m%d-%H%M%S)-$label"
mkdir -p "$out"

r() { ssh -o BatchMode=yes "$host" "$@"; }
d() { r "sudo -n docker $(printf '%q ' "$@")"; }
in_title() { d run --rm --entrypoint sh -v "$root/titles/$title:/t" any360-stream:latest -c "$1"; }
log() { printf '[nas-test %s] %s\n' "$(date +%T)" "$*" | tee -a "$out/summary.txt"; }

if [ -n "$deploy" ]; then
  log "deploying $deploy"
  home=$(r 'echo $HOME')
  scp -q "$deploy" "$host:any360-deploy.tar" || { log "scp failed"; exit 1; }
  d run --rm --entrypoint sh -v "$home:/in:ro" -v "$root/titles/$title:/t" any360-stream:latest \
    -c 'tar -xf /in/any360-deploy.tar -C /t --no-same-owner && chown -R --reference=/t /t' >/dev/null \
    || { log "deploy failed"; exit 1; }
  r 'rm -f any360-deploy.tar'
fi

was_running=$(d inspect -f '{{.State.Running}}' "$play" 2>/dev/null || echo false)
[ "$was_running" = true ] && { log "stopping $play"; d stop -t 20 "$play" >/dev/null; }
restore() {
  d rm -f any360-test >/dev/null 2>&1
  [ "$was_running" = true ] && { log "starting $play again"; d start "$play" >/dev/null; }
}
trap restore EXIT
trap 'exit 130' INT TERM

in_title 'rm -rf /t/logs' >/dev/null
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

# One sample over a 2 s window: GPU busy from the RC6 residency, CPU % per core from /proc/stat.
sampler='g=/sys/class/drm/card0/gt/gt0
read_cpu() { awk "/^cpu[0-9]/{print \$1, \$2+\$3+\$4+\$7+\$8, \$5+\$6}" /proc/stat; }
r0=$(cat $g/rc6_residency_ms); c0=$(read_cpu); t0=$(date +%s%N)
sleep 2
r1=$(cat $g/rc6_residency_ms); c1=$(read_cpu); t1=$(date +%s%N)
busy=$(( 100 - (r1 - r0) * 100000000 / (t1 - t0) ))
cores=$(paste -d" " <(echo "$c0") <(echo "$c1") | awk "{b=\$5-\$2; i=\$6-\$3; printf \"%d \", (b+i)?100*b/(b+i):0}")
temp=$(cat /sys/class/thermal/thermal_zone*/temp 2>/dev/null | sort -n | tail -1)
thr=$(cd $g && for f in throttle_reason_*; do [ "$(cat $f)" = 1 ] && printf "%s," "${f#throttle_reason_}"; done)
avail=$(awk "/MemAvailable/{printf \"%d\", \$2/1024}" /proc/meminfo)
faults=$(cat '"$root/titles/$title"'/logs/*.log 2>/dev/null | grep -c SAVE_CRASH)
echo "gpu_busy=${busy}% gpu=$(cat $g/rps_act_freq_mhz)MHz cores%=[${cores% }] temp=$((temp/1000))C throttle=${thr:-none} host_avail=${avail}MiB faults=$faults"'

fault_at=""
start=$(date +%s)
while [ $(( $(date +%s) - start )) -lt "$seconds" ]; do
  sleep "$sample_every"
  s=$(r "$sampler")
  stats=$(d stats --no-stream --format '{{.CPUPerc}} {{.MemUsage}}' any360-test 2>/dev/null)
  running=$(d inspect -f '{{.State.Running}}' any360-test 2>/dev/null)
  log "t=$(( $(date +%s) - start ))s $s container=[$stats] running=$running"
  if [ -z "$fault_at" ] && [[ "$s" != *"faults=0"* ]]; then
    fault_at=$(( $(date +%s) - start ))
    log "guest fault detected near t=${fault_at}s"
    [ "${STOP_ON_FAULT:-1}" = 1 ] && { sleep 20; break; }
  fi
  [ "$running" = true ] || { log "container stopped"; break; }
done

window=$(d exec any360-test sh -c 'export SWAYSOCK=$(ls /run/any360/sway-ipc.*.sock); swaymsg -t get_tree' 2>/dev/null \
  | grep -E '"(name|app_id)": "' | grep -v -E '"name": "(root|__i3|__i3_scratch|HEADLESS-1|1)"')
echo "$window" > "$out/window.txt"
d stop -t 10 any360-test >/dev/null 2>&1
d logs any360-test > "$out/container.log" 2>&1

in_title 'ls -l /t/logs
  echo "== version and GPU"; grep -h "Any360 0\.\|Any360: Vulkan device\|GPU binding" /t/logs/*.log | head -5
  echo "== first fault"; for f in $(ls -tr /t/logs/*.log); do grep -n -m1 -B40 SAVE_CRASH "$f" && break; done | cut -c1-300
  echo "== last lines"; tail -n 15 "$(ls -t /t/logs/*.log | head -1)" | cut -c1-300' > "$out/log-extract.txt" 2>&1
mkdir -p "$out/logs"
d run --rm --entrypoint sh -v "$root/titles/$title:/t:ro" any360-stream:latest \
  -c 'cd /t/logs && for f in *.log; do grep -v "Too few processor cores\|Unhandled guest access violation\|SAVE_CRASH" "$f" > "/tmp/$f"; done; cd /tmp && tar -czf - *.log' \
  | tar -xzf - -C "$out/logs"
main_log=$(ls -t "$out/logs" | head -1)
echo "=== $label ($main_log)" > "$out/runs.txt"
grep -h "Any360: [0-9.]* FPS" "$out/logs/"*.log | cut -c1-400 > "$out/fps.txt"

log "window: $(echo "$window" | tr -s ' \n' ' ')"
log "fps lines: $(wc -l < "$out/fps.txt"); last: $(grep 'diagnostics off' "$out/fps.txt" | tail -1 | grep -o 'Any360: .*' | cut -c1-200)"
[ -n "$fault_at" ] && log "RESULT: guest fault near t=${fault_at}s" || log "RESULT: no guest fault in ${seconds}s"
log "results in $out"
