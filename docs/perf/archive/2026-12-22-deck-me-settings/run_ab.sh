#!/bin/bash
# Alternating A/B launches of a title on the Deck. Everything stays in ~/any360-tests.
# run_ab.sh <name> <exe> <seconds> <runs> <common args> -- <variant A env/args> -- <variant B env/args> [-- C ...]
# A variant spec: "ENV=1 ENV2=x | --arg1 --arg2" (env before the bar, args after).
set -u
T=~/any360-tests; NAME=$1; EXE=$2; SECS=$3; RUNS=$4; COMMON=$5; shift 5
VARIANTS=(); while [ $# -gt 0 ]; do [ "$1" = "--" ] && { shift; VARIANTS+=("$1"); shift; continue; }; shift; done
OUT=$T/results/$NAME; mkdir -p "$OUT"; RUNSFILE=$OUT/runs.txt; : > "$RUNSFILE"
BUILD=$(dirname "$EXE"); LOGS=$BUILD/logs; mkdir -p "$LOGS"
export DISPLAY=:0 WAYLAND_DISPLAY=wayland-0 XDG_RUNTIME_DIR=/run/user/1000
G=/sys/class/drm/card0/device; HW=$(grep -l amdgpu /sys/class/hwmon/*/name | head -1 | xargs dirname)
C=/sys/devices/system/cpu
state() {  # power and idle state, read only
  echo "power1_cap $(cat $HW/power1_cap) power2_cap $(cat $HW/power2_cap 2>/dev/null) dpm_level $(cat $G/power_dpm_force_performance_level)"
  echo "governor $(cat $C/cpu0/cpufreq/scaling_governor) epp $(cat $C/cpu0/cpufreq/energy_performance_preference) cpu_max_khz $(cat $C/cpu0/cpufreq/scaling_max_freq)"
  echo "power_profile $(powerprofilesctl get 2>/dev/null || cat /sys/firmware/acpi/platform_profile 2>/dev/null || echo none)"
  echo "ac $(cat /sys/class/power_supply/ACAD/online) battery $(cat /sys/class/power_supply/BAT1/capacity)% steam_running $(pgrep -c -x steam)"
  echo "display $(kscreen-doctor -o 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g' | grep -o '[0-9]*x[0-9]*@[0-9.]*\*' | head -1)"
  echo "screenlock autolock $(kreadconfig6 --file kscreenlockerrc --group Daemon --key Autolock) timeout $(kreadconfig6 --file kscreenlockerrc --group Daemon --key Timeout); idle inhibited by systemd-inhibit for each launch"
}
for ((r=1; r<=RUNS; r++)); do
  for ((v=0; v<${#VARIANTS[@]}; v++)); do
    spec=${VARIANTS[$v]}; envs=${spec%%|*}; args=${spec#*|}
    tag="v$v-r$r"; before=$(ls "$LOGS" 2>/dev/null | sort)
    state > "$OUT/$tag.state.txt"
    if [ -n "${SEED:-}" ]; then rm -rf "$UDATA"; mkdir -p "$UDATA"; cp -a "$SEED/." "$UDATA/"; fi  # same saves every launch
    ( cd "$BUILD"; exec systemd-inhibit --what=idle --who=any360-tests --why=benchmark env $envs "$EXE" $COMMON $args ) > "$OUT/$tag.stdout" 2>&1 &
    pid=$!; t0=$(date +%s)
    { echo "t gpu_busy sclk_mhz gpu_w temp_c rss_mb $(seq -s' ' -f 'cpu%g' 0 7) $(seq -s' ' -f 'mhz%g' 0 7)"
      prev=($(awk '/^cpu[0-9]/{print $2+$3+$4+$5+$6+$7+$8, $5+$6}' /proc/stat | tr '\n' ' '))
      while kill -0 $pid 2>/dev/null; do
        sleep 1
        cur=($(awk '/^cpu[0-9]/{print $2+$3+$4+$5+$6+$7+$8, $5+$6}' /proc/stat | tr '\n' ' '))
        pc=""; for ((i=0;i<8;i++)); do dt=$(( cur[2*i]-prev[2*i] )); di=$(( cur[2*i+1]-prev[2*i+1] )); pc+=" $(( dt>0 ? 100*(dt-di)/dt : 0 ))"; done
        prev=("${cur[@]}")
        gp=$(pgrep -n -f "^$EXE" || true); rss=$( [ -n "$gp" ] && awk '/VmRSS/{print int($2/1024)}' /proc/$gp/status 2>/dev/null )
        sclk=$(grep '\*' $G/pp_dpm_sclk | awk '{print $2}' | tr -d 'Mhz')
        mhz=""; for ((i=0;i<8;i++)); do mhz+=" $(( $(cat $C/cpu$i/cpufreq/scaling_cur_freq)/1000 ))"; done
        echo "$(( $(date +%s)-t0 )) $(cat $G/gpu_busy_percent) $sclk $(( $(cat $HW/power1_average 2>/dev/null || echo 0)/1000000 )) $(( $(cat $HW/temp1_input)/1000 )) ${rss:-0}$pc$mhz"
      done; } > "$OUT/$tag.usage.txt" &
    mon=$!
    while kill -0 $pid 2>/dev/null && (( $(date +%s)-t0 < SECS )); do sleep 1; done
    kill -TERM $pid 2>/dev/null; sleep 3; kill -KILL $pid 2>/dev/null; wait $pid 2>/dev/null; wait $mon 2>/dev/null
    log=$(comm -13 <(echo "$before") <(ls "$LOGS" | sort) | tail -1)
    [ -n "$log" ] && cp "$LOGS/$log" "$OUT/$tag.log"
    echo "=== $spec ($tag.log)" >> "$RUNSFILE"
    echo "$(date +%T) $tag done after $(( $(date +%s)-t0 )) s, log ${log:-none}"
    sleep 5
  done
done
echo ALLDONE
