#!/usr/bin/env bash
# Runs the bind-mounted title on the container's Wayland display and removes the shared memory files it leaves.
#   TITLE_DIR   folder holding the title's Linux build (executable, librexruntime.so, its .toml, assets...)
#   TITLE_EXE   executable name inside TITLE_DIR (found automatically when the folder holds one executable)
#   TITLE_ARGS  arguments, shell-quoted
set -uo pipefail

log() { printf '[any360-title] %s\n' "$*"; }

: "${TITLE_DIR:=/title}"
: "${TITLE_ARGS:=}"
: "${XDG_RUNTIME_DIR:=/run/any360}"
: "${CACHE_DIR:=/cache}"
export XDG_RUNTIME_DIR

if [ -z "${WAYLAND_DISPLAY:-}" ]; then
  for sock in "$XDG_RUNTIME_DIR"/wayland-*; do
    [ -S "$sock" ] && export WAYLAND_DISPLAY="${sock##*/}" && break
  done
fi
if [ -z "${DISPLAY:-}" ]; then
  for sock in /tmp/.X11-unix/X*; do
    [ -S "$sock" ] && export DISPLAY=":${sock##*/X}" && break
  done
fi
: "${PULSE_SERVER:=unix:$XDG_RUNTIME_DIR/pulse/native}"
export PULSE_SERVER

if [ -z "${TITLE_EXE:-}" ]; then
  mapfile -t candidates < <(find "$TITLE_DIR" -maxdepth 1 -type f -perm -u+x ! -name '*.so*' ! -name '*.sh' 2>/dev/null)
  if [ "${#candidates[@]}" -ne 1 ]; then
    log "ERROR: set TITLE_EXE; $TITLE_DIR holds ${#candidates[@]} executables: ${candidates[*]:-none}"
    exit 2
  fi
  TITLE_EXE="$(basename "${candidates[0]}")"
fi
exe="$TITLE_DIR/$TITLE_EXE"
if [ ! -f "$exe" ]; then
  log "ERROR: $exe not found (is the title's folder mounted on $TITLE_DIR?)"
  exit 2
fi
[ -x "$exe" ] || chmod u+x "$exe" 2>/dev/null || true

export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-wayland}"
export SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-pulseaudio}"
export MESA_SHADER_CACHE_DIR="${MESA_SHADER_CACHE_DIR:-$CACHE_DIR/mesa}"
if [ "${SDL_NO_UDEV:-0}" = 1 ]; then
  export SDL_JOYSTICK_DISABLE_UDEV=1
fi

clean_shm() {
  local f
  for f in /dev/shm/*; do
    [ -f "$f" ] || continue
    if ! grep -qsF "$f" /proc/[0-9]*/maps 2>/dev/null && [ -z "$(find /proc/[0-9]*/fd -lname "$f" -print -quit 2>/dev/null)" ]; then
      log "removing stale shared memory $f"
      rm -f -- "$f"
    fi
  done
}

eval "set -- $TITLE_ARGS"
clean_shm
log "starting $exe $*"
cd "$TITLE_DIR" || exit 2
"$exe" "$@" &
child=$!
trap 'kill -TERM "$child" 2>/dev/null' TERM INT HUP
wait "$child"
status=$?
while kill -0 "$child" 2>/dev/null; do
  wait "$child"
  status=$?
done
trap - TERM INT HUP
log "title exited (status $status)"
clean_shm
exit "$status"
