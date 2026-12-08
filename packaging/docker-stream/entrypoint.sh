#!/usr/bin/env bash
# Starts sound, a headless Wayland compositor on the GPU, Sunshine, and (TITLE_LAUNCH=boot) the title.
# Exits when the compositor or Sunshine stops, so the container's restart policy brings everything back.
set -uo pipefail

log() { printf '[any360-stream] %s\n' "$*"; }

: "${XDG_RUNTIME_DIR:=/run/any360}"
: "${SUNSHINE_CONFIG_DIR:=/config}"
: "${CACHE_DIR:=/cache}"
: "${STREAM_WIDTH:=1280}" "${STREAM_HEIGHT:=720}" "${STREAM_REFRESH:=60}"
: "${TITLE_LAUNCH:=on-connect}"
: "${TITLE_NAME:=Any360 title}"
: "${XWAYLAND:=0}"
export XDG_RUNTIME_DIR SUNSHINE_CONFIG_DIR CACHE_DIR

case "$XDG_RUNTIME_DIR" in
  /run/?*|/tmp/?*) rm -rf "$XDG_RUNTIME_DIR" ;;
  *) log "WARNING: XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR is not under /run or /tmp; stale sockets are not cleared" ;;
esac
if [ "$XWAYLAND" = 1 ]; then
  rm -f /tmp/.X11-unix/X* /tmp/.X*-lock
fi
mkdir -p "$XDG_RUNTIME_DIR/pulse" "$SUNSHINE_CONFIG_DIR" "$CACHE_DIR/mesa" "$HOME/.config"
chmod 0700 "$XDG_RUNTIME_DIR"
ln -sfn "$SUNSHINE_CONFIG_DIR" "$HOME/.config/sunshine"
export MESA_SHADER_CACHE_DIR="$CACHE_DIR/mesa"
export MESA_SHADER_CACHE_MAX_SIZE="${MESA_SHADER_CACHE_MAX_SIZE:-2G}"

if [ -z "${DRI_NODE:-}" ]; then
  DRI_NODE="$(ls /dev/dri/renderD* 2>/dev/null | head -n1 || true)"
fi
if [ -n "$DRI_NODE" ] && [ -e "$DRI_NODE" ]; then
  log "GPU render node: $DRI_NODE"
  export WLR_RENDER_DRM_DEVICE="$DRI_NODE"
  export WLR_RENDERER="${WLR_RENDERER:-gles2}"
  ENCODER_DEFAULT=vaapi
else
  log "WARNING: no /dev/dri render node; software rendering (llvmpipe) and software encoding only"
  export WLR_RENDERER="${WLR_RENDERER:-pixman}"
  ENCODER_DEFAULT=software
fi
[ -e /dev/uinput ] || log "WARNING: /dev/uinput missing; Moonlight gamepads, keyboard and mouse will not reach the title"

log "Vulkan devices:"
vulkaninfo --summary 2>/dev/null | grep -E 'deviceName|driverName|apiVersion' | sed 's/^/    /' || log "    vulkaninfo found none"
if [ -n "$DRI_NODE" ] && command -v vainfo >/dev/null; then
  vainfo --display drm --device "$DRI_NODE" 2>/dev/null | grep -E 'Driver version|VAProfileH264Main|VAProfileHEVCMain' | sed 's/^/    /' \
    || log "    vainfo: no VA-API driver for $DRI_NODE"
fi

pids=()

log "starting PulseAudio"
pulseaudio --daemonize=no --exit-idle-time=-1 --disallow-exit --log-target=stderr --log-level=error \
  -n --load="module-native-protocol-unix auth-anonymous=1 socket=$XDG_RUNTIME_DIR/pulse/native" \
  --load="module-null-sink sink_name=any360 sink_properties=device.description=Any360" \
  --load="module-always-sink" &
pids+=($!)
export PULSE_SERVER="unix:$XDG_RUNTIME_DIR/pulse/native"

SWAY_CONFIG="$XDG_RUNTIME_DIR/sway.config"
if [ "$XWAYLAND" = 1 ]; then XWAYLAND_MODE=force; else XWAYLAND_MODE=disable; fi
cat > "$SWAY_CONFIG" <<EOF
xwayland $XWAYLAND_MODE
output * bg #000000 solid_color
output HEADLESS-1 mode --custom ${STREAM_WIDTH}x${STREAM_HEIGHT}@${STREAM_REFRESH}Hz
default_border none
default_floating_border none
focus_follows_mouse no
seat * hide_cursor 2000
for_window [all] fullscreen enable
EOF

if [ -z "${SWAY_BACKENDS:-}" ]; then
  if [ -e /dev/uinput ]; then SWAY_BACKENDS=headless,libinput; else SWAY_BACKENDS=headless; fi
fi
log "starting sway (backends $SWAY_BACKENDS, ${STREAM_WIDTH}x${STREAM_HEIGHT}@${STREAM_REFRESH}, renderer $WLR_RENDERER)"
WLR_BACKENDS="$SWAY_BACKENDS" LIBSEAT_BACKEND="${LIBSEAT_BACKEND:-noop}" WLR_LIBINPUT_NO_DEVICES=1 WLR_HEADLESS_OUTPUTS=1 \
  sway --unsupported-gpu -c "$SWAY_CONFIG" &
pids+=($!)

WAYLAND_DISPLAY=""
for _ in $(seq 1 100); do
  for sock in "$XDG_RUNTIME_DIR"/wayland-*; do
    [ -S "$sock" ] && WAYLAND_DISPLAY="${sock##*/}" && break
  done
  [ -n "$WAYLAND_DISPLAY" ] && break
  sleep 0.1
done
if [ -z "$WAYLAND_DISPLAY" ]; then
  log "ERROR: sway did not start (no Wayland socket in $XDG_RUNTIME_DIR)"
  exit 1
fi
export WAYLAND_DISPLAY
for sock in "$XDG_RUNTIME_DIR"/sway-ipc.*.sock; do
  [ -S "$sock" ] && export SWAYSOCK="$sock" && break
done
log "Wayland display: $WAYLAND_DISPLAY"

output_ready=""
for _ in $(seq 1 100); do
  if swaymsg -t get_outputs 2>/dev/null | grep -q '"active": true'; then
    output_ready=1
    break
  fi
  sleep 0.1
done
if [ -z "$output_ready" ]; then
  log "ERROR: sway has no active output after 10 s"
  exit 1
fi
log "sway output:$(swaymsg -p -t get_outputs 2>/dev/null | grep -m1 'Current mode' | sed 's/^ *Current mode://')"

if [ "$XWAYLAND" = 1 ]; then
  for _ in $(seq 1 100); do
    for sock in /tmp/.X11-unix/X*; do
      [ -S "$sock" ] && export DISPLAY=":${sock##*/X}" && break
    done
    [ -n "${DISPLAY:-}" ] && break
    sleep 0.1
  done
  if [ -z "${DISPLAY:-}" ]; then
    log "ERROR: XWAYLAND=1 but sway started no Xwayland (no socket in /tmp/.X11-unix)"
    exit 1
  fi
  log "Xwayland display: $DISPLAY"
fi

CONF="$SUNSHINE_CONFIG_DIR/sunshine.conf"
if [ ! -f "$CONF" ]; then
  log "writing default $CONF"
  {
    echo "sunshine_name = ${SUNSHINE_NAME:-Any360}"
    echo "capture = wlr"
    echo "encoder = ${SUNSHINE_ENCODER:-$ENCODER_DEFAULT}"
    [ -n "$DRI_NODE" ] && echo "adapter_name = $DRI_NODE"
    echo "origin_web_ui_allowed = lan"
    echo "system_tray = disabled"
  } > "$CONF"
fi

if [ -z "${SUNSHINE_WEB_ORIGINS:-}" ]; then
  for ip in $(hostname -I 2>/dev/null); do
    case "$ip" in *:*) ip="[$ip]" ;; esac
    SUNSHINE_WEB_ORIGINS="${SUNSHINE_WEB_ORIGINS:+$SUNSHINE_WEB_ORIGINS,}https://$ip:47990"
  done
fi
sed -i '/^csrf_allowed_origins[[:space:]]*=/d' "$CONF"
if [ -n "${SUNSHINE_WEB_ORIGINS:-}" ]; then
  echo "csrf_allowed_origins = $SUNSHINE_WEB_ORIGINS" >> "$CONF"
  log "web UI origins: $SUNSHINE_WEB_ORIGINS"
fi

APPS="$SUNSHINE_CONFIG_DIR/apps.json"
if [ "$TITLE_LAUNCH" = "on-connect" ]; then
  title_cmd='"cmd": "/usr/local/bin/any360-title", "auto-detach": "false", "wait-all": "true", "exit-timeout": "10",'
else
  title_cmd=''
fi
name_json="$(printf '%s' "$TITLE_NAME" | sed 's/\\/\\\\/g; s/"/\\"/g')"
cat > "$APPS" <<EOF
{
  "env": {},
  "apps": [
    {
      "name": "${name_json}",
      ${title_cmd}
      "image-path": "",
      "output": "$SUNSHINE_CONFIG_DIR/title-launch.log"
    }
  ]
}
EOF

if [ -n "${SUNSHINE_USER:-}" ] && [ -n "${SUNSHINE_PASSWORD:-}" ]; then
  log "setting the Sunshine web UI credentials from SUNSHINE_USER / SUNSHINE_PASSWORD"
  sunshine --creds "$SUNSHINE_USER" "$SUNSHINE_PASSWORD" >/dev/null 2>&1 || log "WARNING: could not set the credentials"
fi

log "starting Sunshine"
(cd "$SUNSHINE_CONFIG_DIR" && QT_QPA_PLATFORM=offscreen exec sunshine "$CONF") &
pids+=($!)

if [ "$TITLE_LAUNCH" = "boot" ]; then
  log "starting the title (restarted whenever it exits)"
  (
    while true; do
      /usr/local/bin/any360-title
      log "restarting the title in 5 s"
      sleep 5
    done
  ) &
  pids+=($!)
else
  log "the title starts when a Moonlight client opens \"$TITLE_NAME\""
fi

shutdown() {
  log "stopping"
  kill -TERM "${pids[@]}" 2>/dev/null
  pkill -TERM -f /usr/local/bin/any360-title 2>/dev/null
  wait
  exit 0
}
trap shutdown TERM INT

wait -n "${pids[@]}"
status=$?
log "a service exited (status $status); stopping the container"
kill -TERM "${pids[@]}" 2>/dev/null
wait
exit 1
