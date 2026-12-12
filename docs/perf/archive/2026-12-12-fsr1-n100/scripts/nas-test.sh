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
# ./nas-test-out), SAMPLE (seconds between samples, default 30), STOP_ON_FAULT (default 1: stop at the first guest
# fault), GDB_ON_FAULT (default 1: attach gdb before stopping), TEST_ENV ("NAME=value ..." for the title's container),
# TITLE_DIR_NAME (folder under titles/ holding the build, default = TITLE), SHOT (1: grab the sway output with grim
# at the end of the run, into stream-shot.png), CLEAR_DATA (default 0; 1 empties the title's test user data folder before the run), COOL_BELOW (default 70: wait
# until the host's hottest thermal zone is below this many degrees C before starting).
# Exit status 3: the host became unreachable or rebooted during the run (a queue of runs should stop).
#
# Output in OUT/<date>-<label>/: summary.txt (samples: GPU busy and frequency, CPU % per core, temperature, throttle
# reasons, memory), fps.txt, runs.txt (the "=== <label> (<log>)" line tools/frame_lows.py reads), logs/ (the title's
# logs before any fault), logs-after-fault/, gdb.txt (busiest threads and backtraces at the fault), log-extract.txt, window.txt, container.log.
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
tdir="${TITLE_DIR_NAME:-$title}"
sample_every="${SAMPLE:-30}"
out="${OUT:-./nas-test-out}/$(date +%Y%m%d-%H%M%S)-$label"
mkdir -p "$out"

r() { ssh -o BatchMode=yes "$host" "$@"; }
d() { r "sudo -n docker $(printf '%q ' "$@")"; }
in_title() { d run --rm --entrypoint sh -v "$root/titles/$tdir:/t" any360-stream:latest -c "$1"; }
log() { printf '[nas-test %s] %s\n' "$(date +%T)" "$*" | tee -a "$out/summary.txt"; }

if [ -n "$deploy" ]; then
  log "deploying $deploy"
  home=$(r 'echo $HOME')
  scp -q "$deploy" "$host:any360-deploy.tar" || { log "scp failed"; exit 1; }
  d run --rm --entrypoint sh -v "$home:/in:ro" -v "$root/titles/$tdir:/t" any360-stream:latest \
    -c 'tar -xf /in/any360-deploy.tar -C /t --no-same-owner && chown -R --reference=/t /t' >/dev/null \
    || { log "deploy failed"; exit 1; }
  r 'rm -f any360-deploy.tar'
fi

host_temp() { r 'cat /sys/class/thermal/thermal_zone*/temp' | sort -n | tail -1 | awk '{print int($1/1000)}'; }
cool="${COOL_BELOW:-70}"
until t=$(host_temp); [ "${t:-0}" -lt "$cool" ]; do log "waiting for the host to cool below ${cool}C (now ${t}C)"; sleep 30; done
boot_before=$(r "awk '/^btime/{print \$2}' /proc/stat")

was_running=$(d inspect -f '{{.State.Running}}' "$play" 2>/dev/null || echo false)
[ "$was_running" = true ] && { log "stopping $play"; d stop -t 20 "$play" >/dev/null; }
restore() {
  d rm -f any360-test >/dev/null 2>&1
  [ "$was_running" = true ] && { log "starting $play again"; d start "$play" >/dev/null; }
}
trap restore EXIT
trap 'exit 130' INT TERM

in_title 'rm -rf /t/logs' >/dev/null
if [ "${CLEAR_DATA:-0}" = 1 ]; then
  d run --rm --entrypoint sh -v "$root/test/data:/d" any360-stream:latest -c "rm -rf /d/$title && mkdir /d/$title" >/dev/null
  log "cleared $root/test/data/$title"
fi
env_args=()
for e in ${TEST_ENV:-}; do env_args+=(-e "$e"); done
d rm -f any360-test >/dev/null 2>&1
log "label=$label seconds=$seconds args=$args"
d run -d --name any360-test --network host --shm-size 2g -m 4g --memory-swap 4g \
  --device /dev/dri --device /dev/uinput --device-cgroup-rule 'c 13:* rmw' \
  --group-add 44 --group-add 107 --group-add 105 \
  -e TITLE_NAME="$title" -e TITLE_EXE="$exe" -e TITLE_LAUNCH=boot -e TITLE_ARGS="$args" "${env_args[@]}" \
  -v "$root/titles/$tdir:/title" -v "$root/games/$title:/game:ro" \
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
faults=$(cat '"$root/titles/$tdir"'/logs/*.log 2>/dev/null | grep -c -e SAVE_CRASH -e "Any360 guest fault")
echo "gpu_busy=${busy}% gpu=$(cat $g/rps_act_freq_mhz)MHz cores%=[${cores% }] temp=$((temp/1000))C throttle=${thr:-none} host_avail=${avail}MiB faults=$faults"'

# The title's logs, without the repeated fault and core-count lines, copied while no fault has happened: a fault loop
# fills the rotating logs in seconds and pushes out everything before it.
copy_logs() {
  rm -rf "$1"; mkdir -p "$1"
  d run --rm --entrypoint sh -v "$root/titles/$tdir:/t:ro" any360-stream:latest -c 'cd /t/logs 2>/dev/null || exit 0
    for f in *.log; do grep -v "Too few processor cores\|Unhandled guest access violation\|SAVE_CRASH" "$f" > "/tmp/$f"; done
    cd /tmp && tar -czf - *.log' | tar -xzf - -C "$1" 2>/dev/null
}

# Fed to a sidecar sharing the title's PID namespace: the busiest threads over 2 s, then every thread's backtrace.
read -r -d '' gdb_script <<'EOF'
exe=$1
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq gdb binutils >/dev/null 2>&1
pid=$(pgrep -x "$exe" | head -1); echo "pid $pid exe $(readlink /proc/$pid/exe)"
readelf -n /title/$exe | grep -i "build id"
cpu() { for t in /proc/$pid/task/*; do echo "${t##*/} $(cut -d' ' -f14,15 $t/stat) $(tr ' ' _ < $t/comm)"; done; }
cpu > /tmp/a; sleep 2; cpu > /tmp/b
echo "== busiest threads over 2 s (ticks, lwp, name)"
awk 'NR==FNR {a[$1]=$2+$3; next} {print $2+$3-a[$1], $1, $4}' /tmp/a /tmp/b | sort -rn | head -6
gdb -q /title/$exe -p $pid -batch -ex "set pagination off" -ex "set sysroot /" -ex "info sharedlibrary" \
  -ex "info threads" -ex "thread apply all bt 16" 2>&1
EOF

fault_at=""
host_lost=0
start=$(date +%s)
while [ $(( $(date +%s) - start )) -lt "$seconds" ]; do
  sleep "$sample_every"
  s=$(r "$sampler")
  if [ -z "$s" ]; then
    log "host unreachable at t=$(( $(date +%s) - start ))s; stopping the run"
    host_lost=1
    until r true 2>/dev/null; do sleep 15; done
    break
  fi
  stats=$(d stats --no-stream --format '{{.CPUPerc}} {{.MemUsage}}' any360-test 2>/dev/null)
  running=$(d inspect -f '{{.State.Running}}' any360-test 2>/dev/null)
  log "t=$(( $(date +%s) - start ))s $s container=[$stats] running=$running"
  if d logs any360-test 2>&1 | grep -q "title exited"; then
    log "the title exited: $(d logs any360-test 2>&1 | grep -m1 'title exited')"
    [ -z "$fault_at" ] && fault_at=$(( $(date +%s) - start ))
    break
  fi
  if [[ "$s" == *"faults=0"* ]]; then
    copy_logs "$out/logs"
  elif [ -z "$fault_at" ]; then
    fault_at=$(( $(date +%s) - start ))
    log "guest fault detected near t=${fault_at}s"
    if [ "${GDB_ON_FAULT:-1}" = 1 ]; then
      log "attaching gdb"
      printf '%s\n' "$gdb_script" | d run -i --rm --pid=container:any360-test --cap-add SYS_PTRACE \
        --security-opt seccomp=unconfined -v "$root/titles/$tdir:/title:ro" \
        -v "$root/test/apt/archives:/var/cache/apt/archives" -v "$root/test/apt/lists:/var/lib/apt/lists" \
        --entrypoint sh any360-stream:latest -s "$exe" > "$out/gdb.txt" 2>&1
    fi
    [ "${STOP_ON_FAULT:-1}" = 1 ] && { sleep 5; break; }
  fi
  [ "$running" = true ] || { log "container stopped"; break; }
done

if [ "${SHOT:-0}" = 1 ] && [ -z "$fault_at" ] && [ "$running" = true ]; then
  log "grabbing the stream output with grim"
  d exec any360-test sh -c 'command -v grim >/dev/null || { apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq grim; } >/dev/null 2>&1
    export WAYLAND_DISPLAY=$(cd /run/any360 && ls wayland-* | grep -v lock | head -1) XDG_RUNTIME_DIR=/run/any360
    grim -t png /tmp/shot.png && cat /tmp/shot.png' > "$out/stream-shot.png" 2>/dev/null
  log "shot: $(wc -c < "$out/stream-shot.png") bytes"
fi

window=$(d exec any360-test sh -c 'export SWAYSOCK=$(ls /run/any360/sway-ipc.*.sock); swaymsg -t get_tree' 2>/dev/null \
  | grep -E '"(name|app_id)": "' | grep -v -E '"name": "(root|__i3|__i3_scratch|HEADLESS-1|1)"')
echo "$window" > "$out/window.txt"
d stop -t 10 any360-test >/dev/null 2>&1
d logs any360-test > "$out/container.log" 2>&1

in_title 'ls -l /t/logs
  echo "== version and GPU"; grep -h "Any360 0\.\|Any360: Vulkan device\|GPU binding" /t/logs/*.log | head -5
  echo "== first fault"; for f in $(ls -tr /t/logs/*.log); do grep -n -m1 -B40 SAVE_CRASH "$f" && break; done | cut -c1-300
  echo "== last lines"; tail -n 15 "$(ls -t /t/logs/*.log | head -1)" | cut -c1-300' > "$out/log-extract.txt" 2>&1
if [ -n "$fault_at" ]; then copy_logs "$out/logs-after-fault"; else copy_logs "$out/logs"; fi
mkdir -p "$out/logs"
main_log=$(ls -t "$out/logs" | head -1)
echo "=== $label ($main_log)" > "$out/runs.txt"
grep -h -e "Any360: [0-9.]* FPS" -e "Any360: the runtime's GPU: [0-9.]* FPS" "$out/logs/"*.log | cut -c1-400 > "$out/fps.txt"

log "window: $(echo "$window" | tr -s ' \n' ' ')"
log "fps lines: $(wc -l < "$out/fps.txt"); last: $(grep -e 'diagnostics off' -e "runtime's GPU" "$out/fps.txt" | tail -1 | grep -o 'Any360: .*' | cut -c1-200)"
log "peak temperature: $(grep -o 'temp=[0-9]*' "$out/summary.txt" | cut -d= -f2 | sort -n | tail -1)C"
boot_after=$(r "awk '/^btime/{print \$2}' /proc/stat")
rebooted=0
[ "$boot_after" != "$boot_before" ] && { rebooted=1; log "HOST REBOOTED during the run (boot time $boot_before -> $boot_after)"; }
[ -n "$fault_at" ] && log "RESULT: guest fault near t=${fault_at}s" || log "RESULT: no guest fault in ${seconds}s"
log "results in $out"
if [ "$rebooted" = 1 ] || [ "$host_lost" = 1 ]; then exit 3; fi
exit 0
