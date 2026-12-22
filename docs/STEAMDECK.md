# Steam Deck (SteamOS 3)

How Any360's Linux deliverables install and run on a Steam Deck, and what to check there. SteamOS 3 is Arch-based
with a read-only system: apps come as Flatpaks (Discover, or `flatpak install --user`) or run from the home folder.
There is no `apt`, no writable `/usr`, and no root by default. Flathub is set up out of the box.

## What runs there

| Deliverable | Made by | On SteamOS |
|---|---|---|
| `any360-launcher-<version>-linux-x86_64.flatpak` (Open edition, on releases from 0.3.3) | Any360Launcher `tools/ci/build-local.ps1 -Flatpak` | **The way to install the launcher.** GNOME 51 runtime from Flathub, nothing outside `~` |
| `<Repo>-<tag>-linux-x64.flatpak` (on every title's current release since 2026-12-21) | [tools/title_flatpak.py](../tools/title_flatpak.py) from the raw Linux zip | **The way to play a title without the launcher**, from Gaming Mode. freedesktop 26.08 runtime |
| `<Repo>-<tag>-linux-x64.zip` (raw) | Any360Catalog `package_build.py` | Runs from any folder in `~` (glibc 2.31+, X11/Wayland, Vulkan; its `lib/` C++ runtime is only used on older systems). It needs the game folder on its command line (`--game_data_root=`): the launcher's store installs it and passes it |
| `<Repo>-<tag>-linux-x64-standalone.zip` | Any360Catalog `package_standalone.py` | The micro-launcher needs the system's WebKitGTK 4.1, which SteamOS does not promise: not checked. The title's Flatpak does its job on the Deck |
| Any360 Launcher AppImage | Any360Launcher `build-linux.sh` | Fallback only. 0.3.2's does not start (the NetVue shell looked for the .NET library beside its executable, `usr/bin`, the bundle puts it in `usr/lib/<product>`); fixed in 0.3.3 (NetVue's shell also looks in Tauri's resource folder; every Linux package is start-checked at build time) |
| Any360 Launcher `.deb` | Any360Launcher `build-linux.sh` | **Not for SteamOS**: needs `dpkg`/`apt` and root to write `/usr`. 0.3.2's has the same library path problem as the AppImage, fixed in 0.3.3 |

## Install

In Desktop Mode (Steam button > Power > Switch to Desktop):

1. Download the `.flatpak` (the launcher's from its release, a title's from the title's release).
2. Open it with Discover, or in Konsole (for bundles made before the AppStream fix, see Known limits):

       flatpak install --user ./any360-launcher-0.3.5-linux-x86_64.flatpak
       flatpak install --user ./MirrorsEdgeRewrite-v0.1.865.1-linux-x64.flatpak

   The runtime (`org.gnome.Platform//51` for the launcher, `org.freedesktop.Platform//26.08` for a title) and the
   Vulkan driver extension come from Flathub on the first install.
3. Update: install the newer `.flatpak` the same way. Remove: `flatpak uninstall --user <app id>`; the data in
   `~/.var/app/<app id>` stays unless `--delete-data` is added.

App ids: the launcher `io.github.gaetanvigner.any360launcher`, a title `io.github.gaetanvigner.any360.<id>` (`<id>`
as in `titles/<id>`, for example `io.github.gaetanvigner.any360.mirrorsedge`).

## Where things are

| | Launcher Flatpak | Title Flatpak |
|---|---|---|
| Settings | `~/.var/app/io.github.gaetanvigner.any360launcher/config/Any360Launcher` | - |
| Installed titles | `~/.var/app/io.github.gaetanvigner.any360launcher/data/Any360/titles/<id>` (build, game, user data) | the port inside the Flatpak |
| Game files | the title's `game/` folder, activated from your disc by the launcher | the first holding `default.xex` (in any case: a disc's `DEFAULT.XEX` counts) of: `--game_data_root=`, `$ANY360_GAME_DIR`, `~/.var/app/<app id>/data/game`, the launcher Flatpak's activated `titles/<id>/game`, `~/.local/share/Any360/titles/<id>/game`, `/run/media/.../Any360Library/<id>/game` |
| Saves, profile, screenshots | the title's `user_data` in its bundle | `~/.var/app/<app id>/data/user_data` |

A title played from its own Flatpak and from the launcher keeps two separate sets of saves (the two sandboxes do
not share their data). Copy `user_data` across to move them.

## Permissions

| | Launcher | Title | Why |
|---|---|---|---|
| `--device=all` | yes | yes | the GPU (Vulkan, RADV) and the controllers (`/dev/input`, `/dev/hidraw`, Steam Input's virtual pad) |
| `--socket=wayland`, `--socket=x11`, `--share=ipc` | yes | yes | the window: KWin (Wayland) in Desktop Mode, gamescope's Xwayland in Gaming Mode (so X11 is always given, not only as a fallback) |
| `--socket=pulseaudio` | yes | yes | sound (PipeWire's Pulse server) |
| `--share=network` | yes | no | the catalog and the GitHub downloads |
| `--filesystem=/run/media` | read-write | read-only | the microSD card and USB drives (an `Any360Library` there) |
| `--filesystem=xdg-data/Any360/titles:ro` | - | yes | titles activated by a launcher outside Flatpak (AppImage) |
| `--filesystem=~/.var/app/io.github.gaetanvigner.any360launcher/data/Any360/titles:ro` | - | yes | titles activated by the launcher Flatpak |

No access to the rest of the home folder or the system. Another folder (a second drive, a folder of disc images):

    flatpak override --user --filesystem=/path/to/folder io.github.gaetanvigner.any360launcher
    flatpak override --user --filesystem=/path/to/game:ro io.github.gaetanvigner.any360.<id>

The launcher's file dialogs (disc image, new install folder) are zenity's, built into the Flatpak; inside a sandbox
GTK hands them to the desktop portal, so a file chosen outside these folders should reach the launcher as a
`/run/user/1000/doc/...` path that keeps working for that app (check 2 below).

Titles the launcher starts run **inside the launcher's sandbox**, on its runtime, as its child process (Any360Launcher
`docs/FLATPAK.md` says why): they get the launcher's permissions, no more.

## Gaming Mode

1. In Desktop Mode, open Steam > Games > Add a Non-Steam Game to My Library, tick **Any360 Launcher** (or a title
   installed as a Flatpak: its game name), Add Selected Programs. Steam starts them with `flatpak run <app id>`.
2. Back in Gaming Mode, they are in the Library under Non-Steam. The launcher should open its Big Picture view by
   itself there: it reads Steam's `SteamDeck` / `SteamGamepadUI` environment, which `flatpak run` passes into the
   sandbox (check 6).
3. Steam Input: keep the default "Gamepad" layout. The Deck's controls should reach the titles as Steam's virtual
   Xbox pad, with Any360's Steam Deck prompts (docs/GLYPHS.md); a title started by the launcher is the launcher's
   child process, so it should get the launcher's layout (check 6).
   In Desktop Mode, Steam's desktop layout also moves the mouse with the right stick, next to the pad the title reads.
   While a pad is in use, the title's window holds the pointer hidden in its middle (`any360_pointer_lock`, on by
   default, titles on Any360 with this setting; `layer/host/rexglue/src/pointer_lock.cpp`): it comes back 3 seconds after
   the pad's last input, and at once for an overlay. A title on ReXGlue 0.8 (GTK window) cannot do it.
4. Arguments for a title (for example a game folder elsewhere): Properties > Launch Options, added after the app id
   in the target Steam wrote (`flatpak run io.github.gaetanvigner.any360.<id> --game_data_root=/run/media/...`).

## Known limits

- Not yet run on a Deck. Checked in WSL (Ubuntu 22.04, no real GPU, 2026-12-21): both bundles install; the
  launcher loads its library and gets to GTK (no display tried); in its title Flatpak, Mirror's Edge (v0.1.847.1)
  under a virtual X display creates its Vulkan device (llvmpipe) and swapchain, starts SDL input, writes its log in
  the app's data and finds the launcher's game folder, up to the missing game files. The GPU on RADV, controllers,
  sound and Gaming Mode are what the checks below are for.
- A title given a game folder without `default.xex` stops at "Entrypoint XEX not found" without exiting (the
  runtime's behaviour): the start script only picks a folder that holds `default.xex`, in any case. The runtime asks
  for `game:\default.xex` as written, which a Linux file system matches only in lower case; a port's
  `OnLoadXexImage` calls `any360::host::rexglue::UseEntryXexName(game_data_root(), xex_image)` and its
  `OnConfigurePaths` tests a folder with `HoldsEntryXex`, so a disc copied with `DEFAULT.XEX` starts as it is.
- A title Flatpak has no network: titles do not use it today (no system link, no Live).
- A title Flatpak finds a game the launcher activated only in the folders listed above; a library on another drive
  needs `--game_data_root=` (or `ANY360_GAME_DIR`) and a `flatpak override` for that folder.
- Two sets of saves (launcher and title Flatpak), see above.
- Launcher 0.3.2's AppImage and `.deb` do not start (the library path above); 0.3.3's do.
- Discover's Launch button does nothing for launchers 0.3.3 and 0.3.4 and the title bundles published on
  2026-12-21 (seen on a Deck, 2026-12-22): they carry no AppStream data, so Discover finds no desktop entry to start.
  Start them from the application menu, Steam, or `flatpak run <app id>`. Launcher 0.3.5 carries it (its
  `build-linux.sh` writes the catalog itself, as `appstream-compose` is off for Ubuntu 22.04's flatpak-builder), and
  so do title bundles built since by the title tool; a title's next release brings it. Not yet checked on a Deck.
- Launchers up to 0.3.4 cannot activate a disc whose entry XEX is not written `default.xex` (Crackdown's
  `Default.xex`, Split/Second's `DEFAULT.XEX`: "Could not find file .../default.xex" on a Deck, 2026-12-22): they
  copy it under the disc's name, and Linux file names keep their case. 0.3.5 writes it as `default.xex` and finds it
  in any case.

## Checks on the Deck (with the owner's hands)

Each needs the owner's OK before it is run. Report the result line by line.

1. Desktop Mode: `flatpak install --user` of the launcher bundle pulls `org.gnome.Platform//51`, installs, and the
   launcher opens from the application menu (catalog visible: network).
2. Launcher: Store > a title with a Linux build > Download; Activate with the disc (the file dialog opens, an `.iso`
   on the microSD card is accepted); Play: the title shows its window title "<game> | Any360 <version> (<commit>)".
3. In that title: picture (RADV, no validation errors in the log), sound, the Deck's controls and the Steam Deck
   prompts; quit cleanly back to the launcher (Playtime counts the session).
4. Title Flatpak: `flatpak install --user` of `<Repo>-<tag>-linux-x64.flatpak`; `flatpak run <app id>` finds the
   game activated in step 2 (log line with the game folder) and writes saves under
   `~/.var/app/<app id>/data/user_data`.
5. Without a game: `flatpak run <app id>` exits with "no game folder" and the three ways out.
6. Gaming Mode: both added as non-Steam games start from the Library; the launcher opens in Big Picture; the title
   gets the controller with the default layout; Steam's overlay (Steam button) works over both.
7. Suspend and resume the Deck during a title: it comes back running.
8. `flatpak uninstall --user` of both: nothing left outside `~/.var/app`.

## Building the Flatpaks

Both build on Linux (here: WSL Ubuntu-22.04) with `flatpak-builder` and Flathub's SDKs for the build user:

    flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
    flatpak install --user flathub org.gnome.Sdk//51 org.freedesktop.Sdk//26.08

- The launcher: `tools\ci\build-local.ps1 -Platforms linux -Editions Open -Flatpak` in Any360Launcher (its
  `packaging/flatpak` manifest; `tools/ci/setup-linux.sh` installs the tools).
- A title, from its raw Linux zip (any port, the same way):

      python3 -I tools/title_flatpak.py <Repo>-<tag>-linux-x64.zip --id <id> --name "<Game name>" [--icon title.png]

  It writes `<Repo>-<tag>-linux-x64.flatpak` beside the zip ([RELEASE.md](RELEASE.md) says when a release carries it).
  It needs flatpak-builder on the PATH (Any360Launcher's `tools/ci/setup-linux.sh` installs it with apt). From
  Windows, through a login shell so that a user-installed flatpak-builder is found too:
  `wsl -d Ubuntu-22.04 -- bash -lc 'python3 -I tools/title_flatpak.py ...'` from the checkout's `/mnt/...` path.
  Tests: `tools/test_title_flatpak.py`.
