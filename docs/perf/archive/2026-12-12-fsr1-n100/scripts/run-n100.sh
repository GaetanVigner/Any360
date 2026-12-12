#!/usr/bin/env bash
# The FSR 1 measure on the N100 (owner's NAS), from this PC over ssh. Touches only any360-* containers, the
# any360-stream image and /mnt/Main/any360 (its own build folder titles/crackdown-fsr; the play build in
# titles/crackdown is left alone).
#   run-n100.sh gfx   <gfx-fsr-tests.tar>          gfx_render_tests + gfx_fsr_bench in a throwaway container
#   run-n100.sh prep  <crackdown-fsr-<rev>.tar>    titles/crackdown-fsr = assets/glyphs/toml of titles/crackdown + build
#   run-n100.sh game  <pairs> [seconds]            alternating blit / fsr1 runs at 1920x1080, uncapped
#   run-n100.sh enc   [seconds]                    blit at 1280x720 (for the encode comparison, with a client)
# Every step stops at the first host reboot or host loss (nas-test.sh exit 3).
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="${NAS_HOST:-nas}"
root="${ANY360_ROOT:-/mnt/Main/any360}"
out="${OUT:-$here/../runs}"
r() { ssh -o BatchMode=yes "$host" "$@"; }
d() { r "sudo -n docker $(printf '%q ' "$@")"; }
boot() { r "awk '/^btime/{print \$2}' /proc/stat"; }

case "${1:?step}" in
gfx)
  tar="${2:?gfx tests tarball}"
  b0=$(boot)
  scp -q "$tar" "$host:any360-gfx-fsr.tar" || exit 1
  home=$(r 'echo $HOME')
  mkdir -p "$out/gfx"
  # gfx_fsr_bench hung on the Windows Radeon: each program gets a time limit.
  d run --rm --name any360-fsr-gfx --device /dev/dri --group-add 44 --group-add 107 --group-add 105 \
    -v "$home:/in:ro" --entrypoint sh any360-stream:latest -c '
      mkdir -p /w && tar -xf /in/any360-gfx-fsr.tar -C /w && cd /w
      echo "== gfx_render_tests"; timeout -s KILL 600 ./gfx_render_tests; echo "exit $?"
      echo "== gfx_fsr_bench --frames 300"; timeout -s KILL 300 ./gfx_fsr_bench --frames 300; echo "exit $?"' \
    > "$out/gfx/n100-gfx.txt" 2>&1
  r 'rm -f any360-gfx-fsr.tar'
  [ "$(boot)" != "$b0" ] && { echo "HOST REBOOTED"; exit 3; }
  grep -i -e fsr -e "failed" -e "exit " -e "^== " "$out/gfx/n100-gfx.txt"
  ;;
prep)
  tar="${2:?crackdown tarball}"
  home=$(r 'echo $HOME')
  scp -q "$tar" "$host:any360-deploy.tar" || exit 1
  d run --rm --entrypoint sh -v "$home:/in:ro" -v "$root/titles:/titles" any360-stream:latest -c '
      set -e; mkdir -p /titles/crackdown-fsr; cd /titles/crackdown
      cp -a assets glyphs crackdown.toml /titles/crackdown-fsr/ 2>/dev/null || cp -a assets glyphs /titles/crackdown-fsr/
      tar -xf /in/any360-deploy.tar -C /titles/crackdown-fsr --no-same-owner
      chown -R --reference=/titles/crackdown /titles/crackdown-fsr; ls -la /titles/crackdown-fsr'
  r 'rm -f any360-deploy.tar'
  ;;
game|enc)
  base="--game_data_root=/game --user_data_root=/data --crackdown_skip_launcher=true --crackdown_skip_intro=true \
--crackdown_frame_rate=0 --any360_gpu_vblank_hz=1000 --any360_gpu=true \
--any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio \
--any360_input_script=12:start,16:a,20:a,24:a,28:a,32:a,40:a,50:a"
  export TITLE=crackdown TITLE_DIR_NAME=crackdown-fsr OUT="$out" SAMPLE=20
  if [ "$1" = enc ]; then
    TEST_ENV="STREAM_WIDTH=1280 STREAM_HEIGHT=720 ANY360_PRESENT_MODE=immediate" \
      bash "$here/nas-test.sh" enc-720-blit "${2:-330}" "$base"; exit $?
  fi
  pairs="${2:?pairs}"; secs="${3:-330}"
  for i in $(seq 1 "$pairs"); do
    shot=0; [ "$i" = 1 ] && shot=1
    for v in blit fsr1; do
      envs="STREAM_WIDTH=1920 STREAM_HEIGHT=1080 ANY360_PRESENT_MODE=immediate"
      [ "$v" = fsr1 ] && envs="$envs ANY360_UPSCALE=fsr1"
      SHOT=$shot TEST_ENV="$envs" bash "$here/nas-test.sh" "1080-$v-$i" "$secs" "$base"
      st=$?; [ "$st" = 3 ] && { echo "host lost or rebooted: queue stopped"; exit 3; }
    done
  done
  ;;
esac
