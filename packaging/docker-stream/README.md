# Streaming an Any360 title from a headless Linux server

A container image that runs a ported title's **Linux build** on a server with no monitor (a NAS, a mini-PC) and
streams it to [Moonlight](https://moonlight-stream.org/) clients with [Sunshine](https://github.com/LizardByte/Sunshine).
Nothing of a game is in the image: the title's Linux build and the game's files are bind-mounted.

Step-by-step deployment on TrueNAS SCALE with Portainer, in French: [GUIDE.fr.md](GUIDE.fr.md). The example
compose file deploys Crackdown; any title built on the ReXGlue runtime / Any360 runs the same way.

| File | |
|---|---|
| [Dockerfile](Dockerfile) | Ubuntu 24.04, Mesa (Vulkan ANV/RADV, EGL), VA-API (Intel media driver), sway, PulseAudio, Sunshine (pinned release, SHA-256 checked) |
| [entrypoint.sh](entrypoint.sh) | Starts PulseAudio, a headless sway on the GPU's render node, Sunshine, and the title when `TITLE_LAUNCH=boot` |
| [run-title.sh](run-title.sh) | Starts the title on the container's Wayland display (`any360-title` in the image; Sunshine's app entry runs it) |
| [healthcheck.sh](healthcheck.sh) | Healthy while sway and Sunshine run and Sunshine's web UI answers |
| [docker-compose.yml](docker-compose.yml) | Example stack (Crackdown on a pool named `Main`), ready for Portainer |

## How it works

```
 host GPU (/dev/dri/renderD128)
   ├─ sway, headless backend, GLES2 renderer ── one virtual output STREAM_WIDTH x STREAM_HEIGHT @ STREAM_REFRESH
   │     └─ the title (SDL Wayland window, fullscreen, Vulkan swapchain on the Wayland surface)
   └─ Sunshine: captures the output (wlroots export-dmabuf), encodes with VA-API, sends to Moonlight
 Moonlight input ─ Sunshine ─ /dev/uinput ─ host kernel + udev ─ /dev/input/event* ─ the title's SDL gamepad
 title sound ─ PulseAudio (null sink) ─ Sunshine's virtual sink ─ Moonlight
```

- The title starts when a Moonlight client opens its entry (`TITLE_LAUNCH=on-connect`, the default) and is stopped
  when the client quits it, so it holds no memory while nobody plays. `TITLE_LAUNCH=boot` starts it with the container
  and restarts it whenever it exits.
- `network_mode: host`: Sunshine uses TCP 47984, 47989, 47990, 48010 and UDP 47998-48000 (48002 and 48010 on older
  clients); on the host network they need no publishing and no NAT. It also lets udev's netlink events about the
  virtual gamepads Sunshine creates reach SDL in the container (udev's events are per network namespace).
- Moonlight's virtual gamepads are created by the host kernel, so they appear in the host's `/dev/input`. The compose
  mounts `/dev/input` and `/run/udev` (read-only) and allows input devices (`c 13:* rmw`). `SDL_NO_UDEV=1` makes SDL
  scan `/dev/input` itself instead of asking udev.
- Keyboard and mouse from Moonlight reach the title through sway's libinput backend, which reads the virtual devices
  Sunshine creates in the host's `/dev/input`; libseat's `noop` backend lets sway (root) open them without a seat
  manager. Without `/dev/uinput` sway runs headless only. `SWAY_BACKENDS` overrides the choice.
- The ReXGlue runtime keeps the guest's memory in a sparse shared memory file in `/dev/shm` (`xenia_memory_*`, 4.5 GB
  of address space, the touched part counted in the container's memory). Docker's default 64 MB `/dev/shm` ends the
  title with SIGBUS at its first frames, so the compose sets `shm_size: 2g`. A file left behind by a title that was
  killed is removed by `any360-title` before the next start and after each exit.
- The processes run as root inside the container (unprivileged container, no extra capabilities): `/dev/uinput` is
  root-only on most hosts.

## Environment

| Variable | Default | |
|---|---|---|
| `TITLE_DIR` | `/title` | Folder of the title's Linux build (mount). Logs are written next to the executable. |
| `TITLE_EXE` | auto | Executable name in `TITLE_DIR` (found automatically when the folder holds exactly one) |
| `TITLE_ARGS` | `--game_data_root=/game --user_data_root=/data` | Title arguments, shell-quoted |
| `TITLE_NAME` | `Any360 title` | Name of the Moonlight app entry |
| `TITLE_LAUNCH` | `on-connect` | `on-connect` or `boot` |
| `STREAM_WIDTH` / `STREAM_HEIGHT` / `STREAM_REFRESH` | `1280` / `720` / `60` | The virtual output's mode |
| `DRI_NODE` | first `/dev/dri/renderD*` | GPU used by the compositor and the encoder |
| `SUNSHINE_USER` / `SUNSHINE_PASSWORD` | unset | Set the web UI credentials at start (otherwise the web UI asks on first visit) |
| `SUNSHINE_WEB_ORIGINS` | `https://<ip>:47990` for each host address | Comma-separated origins the web UI accepts (Sunshine's `csrf_allowed_origins`, rewritten at every start); set it when the UI is reached through a host name or a proxy |
| `SUNSHINE_ENCODER` | `vaapi` with a GPU, else `software` | Written into a new `sunshine.conf` only |
| `SDL_NO_UDEV` | `0` | `1`: SDL finds gamepads by scanning `/dev/input` |
| `XWAYLAND` | `0` | `1`: sway also runs Xwayland and the title gets its `DISPLAY`, for titles whose runtime opens an X11 window (The Simpsons Game: a GTK window forced onto X11) |

## Mounts

| Container | Contents | Access |
|---|---|---|
| `/title` | The title's Linux build: executable, `librexruntime.so`, `librexgpu-xenos.so`, its `.toml`, `assets/`, `glyphs/` | read-write (logs) |
| `/game` | The game's files (the extracted disc, the folder holding `default.xex`), on a case-insensitive file system: titles open their files in any case (Crackdown asks for `default.xex`, the disc has `Default.xex`) | read-only |
| `/data` | User data: saves, settings, the title's pipeline cache | read-write |
| `/config` | Sunshine: `sunshine.conf`, `apps.json` (rewritten at every start), pairing state, certificates, log | read-write |
| `/cache` | Mesa's shader cache | read-write |

## The Simpsons Game

Its runtime (the SDK kept in its repository) opens a GTK window on X11, not an SDL window, so it needs `XWAYLAND: "1"`
(and an image built with GTK 3 and Xwayland, as this Dockerfile does). Its Linux build folder holds `simpsons`,
`librexruntimerd.so`, `libTracyClientrd.so`, `libSPIRV-Tools-sharedrd.so`, `simpsons.toml` (the release's runtime
defaults and the launcher's settings, fullscreen at 720p) and `native_shaders/`. The game's files are the folder the
launcher installs (`gamedata`, with `default.xex`). In the example compose: `container_name: any360-simpsons`,
`TITLE_NAME: "The Simpsons Game"`, `TITLE_EXE: "simpsons"`, `XWAYLAND: "1"`, the `titles/simpsons`,
`games/simpsons` and `data/simpsons` folders, and

```
TITLE_ARGS: "--game_data_root=/game --user_data_root=/data --any360_gpu=true --any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio"
```

`--any360_gpu=true` draws with `any360::gfx` (Any360 0.1.616 or later: it presents in the runtime's GTK window on X11
when the runtime has no SDL window). On the N100 at 720p, uncapped, one launch each: 36.9 FPS (1% low 30.3) against
37.4 on the runtime's GPU. Without the flag, the game runs on the runtime's GPU, whose frame rate Any360 logs
("Any360: the runtime's GPU: ... FPS").

## Building the image

```sh
docker build -t any360-stream:latest packaging/docker-stream
```

`SUNSHINE_VERSION` / `SUNSHINE_SHA256` build arguments select another Sunshine release (its
`sunshine_<version>-1+ubuntu24.04_amd64.deb` asset and that file's SHA-256).

## Checking a running container

```sh
docker exec any360-crackdown vulkaninfo --summary
docker exec any360-crackdown vulkaninfo | grep maxStorageBufferRange   # the renderer needs 512 MB or more
docker exec any360-crackdown vainfo --display drm --device /dev/dri/renderD128
docker logs any360-crackdown
```

## Testing on a remote host

`nas-test.sh [--deploy <build.tar>] <label> <seconds> "<title args>"` is one test cycle on a Docker host reached over
SSH (`NAS_HOST`, default `nas`; the SSH user needs passwordless `sudo docker`). It optionally deploys a title's Linux
build (a tarball of the build folder's files), stops the host's play container, runs the title headless in a
throwaway `any360-test` container (`TITLE_LAUNCH=boot`, no client needed; a route is the title's own input script
argument), samples every `SAMPLE` seconds the GPU busy share (RC6 residency) and frequency, CPU % per core, temperature,
throttle reasons, host and container memory, stops 20 s after the first guest fault (`SAVE_CRASH`, unless
`STOP_ON_FAULT=0`), copies the title's logs back (without the repeated fault and core-count lines) and writes the
frame-rate lines (`fps.txt`), the `runs.txt` line `tools/frame_lows.py` reads, the version, the GPU in use, the lines
before the first fault and the window's title under `OUT/<date>-<label>/`. It starts the play container again at the
end. Saves and Sunshine settings of the test go to `$ANY360_ROOT/test/`.
