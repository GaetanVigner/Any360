# Any360 title streaming image: a headless Wayland compositor on the host GPU, a ported title's Linux build
# (bind-mounted, never baked in) and Sunshine streaming it to Moonlight clients.
#
#   docker build -t any360-stream packaging/docker-stream

FROM ubuntu:24.04

ARG SUNSHINE_VERSION=2026.914.233613
ARG SUNSHINE_SHA256=c38e9c705f650f8705f61702717e99bec34044c5028fcb8f23a08fe041292c21

ENV DEBIAN_FRONTEND=noninteractive \
    LANG=C.UTF-8

SHELL ["/bin/bash", "-o", "pipefail", "-c"]

# Graphics (Mesa: ANV Vulkan, iris EGL/GLES for the compositor), VA-API with Intel's media driver for
# Sunshine's encoder, the compositor, sound, and the libraries a ReXGlue/Any360 title links or loads (SDL in
# librexruntime.so: X11 and Wayland, udev for gamepads, PulseAudio; GTK 3 and Xwayland for runtimes that open a GTK
# window on X11, such as The Simpsons Game's in-tree SDK).
# hadolint ignore=DL3008
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates curl tini procps \
      libvulkan1 mesa-vulkan-drivers vulkan-tools \
      libegl1 libgles2 libgl1-mesa-dri libgbm1 libdrm2 mesa-utils-bin \
      libva2 libva-drm2 libva-wayland2 vainfo intel-media-va-driver-non-free i965-va-driver \
      sway xwayland \
      pulseaudio pulseaudio-utils \
      libx11-6 libx11-xcb1 libxcb1 libxext6 libxrandr2 libxi6 libxcursor1 libxfixes3 libxss1 \
      libwayland-client0 libwayland-cursor0 libwayland-egl1 libxkbcommon0 libdecor-0-0 \
      libudev1 libasound2t64 libpulse0 \
      libgtk-3-0t64 \
 && curl -fsSL -o /tmp/sunshine.deb \
      "https://github.com/LizardByte/Sunshine/releases/download/v${SUNSHINE_VERSION}/sunshine_${SUNSHINE_VERSION}-1+ubuntu24.04_amd64.deb" \
 && echo "${SUNSHINE_SHA256}  /tmp/sunshine.deb" | sha256sum -c - \
 && apt-get install -y --no-install-recommends /tmp/sunshine.deb \
 && rm -f /tmp/sunshine.deb \
 && rm -rf /var/lib/apt/lists/*

COPY entrypoint.sh /usr/local/bin/any360-stream
COPY run-title.sh /usr/local/bin/any360-title
COPY healthcheck.sh /usr/local/bin/any360-health
RUN sed -i 's/\r$//' /usr/local/bin/any360-stream /usr/local/bin/any360-title /usr/local/bin/any360-health \
 && chmod 0755 /usr/local/bin/any360-stream /usr/local/bin/any360-title /usr/local/bin/any360-health \
 && mkdir -p /title /game /data /config /cache

ENV TITLE_DIR=/title \
    TITLE_EXE="" \
    TITLE_NAME="Any360 title" \
    TITLE_ARGS="--game_data_root=/game --user_data_root=/data" \
    TITLE_LAUNCH=on-connect \
    XWAYLAND=0 \
    STREAM_WIDTH=1280 \
    STREAM_HEIGHT=720 \
    STREAM_REFRESH=60 \
    DRI_NODE="" \
    SUNSHINE_CONFIG_DIR=/config \
    CACHE_DIR=/cache \
    XDG_RUNTIME_DIR=/run/any360

VOLUME ["/config", "/cache", "/data"]

EXPOSE 47984/tcp 47989/tcp 47990/tcp 48010/tcp 47998-48000/udp

HEALTHCHECK --interval=60s --timeout=10s --start-period=60s --retries=3 CMD ["/usr/local/bin/any360-health"]

ENTRYPOINT ["/usr/bin/tini", "-g", "--", "/usr/local/bin/any360-stream"]
