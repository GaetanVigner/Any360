# Releasing a title

The rule every game repository follows for a GitHub release. Titles publish by hand with `gh`; the packages are
made by Any360Catalog's `tools/package_build.py` (raw) and `tools/package_standalone.py` (standalone), the
Flatpak by [tools/title_flatpak.py](../tools/title_flatpak.py) from the raw Linux zip, and
[tools/release_check.py](../tools/release_check.py) is the gate: a release is done only once it passes.

## Tag

`v<Any360 version>.<iteration>`: `v0.1.847.1` is the title's first release on Any360 0.1.847, `v0.1.847.2` a
re-release on the same Any360. The Any360 part is the version the build shows (its window title,
`any360::sys::Version()`). Date tags (`v2026.12.14`) are legacy: the releases that carry them stay until the
title's next release; no new date tag.

## Release title

`<Game name> <tag>`, for example `WWE SmackDown vs. Raw 2009 v0.1.865.1`: the game name is the title's catalog
`"title"`, exactly, then one space and the tag. Nothing else: no Any360 version, no platform, no free text (those
go in the notes). A legacy date tag's release has the same form (`Crackdown v2026.12.14`).

## Packages

Exactly these assets, no other file: Windows and Linux, each standalone (with the micro-launcher) and raw (the port
alone, what Any360Launcher's store downloads), and from Any360 0.1.965 (the tag's version) the Linux Flatpak, the
way to play the title on a Steam Deck ([STEAMDECK.md](STEAMDECK.md)):

| Asset | |
|---|---|
| `<Repo>-<tag>-windows-x64-standalone.zip` | Windows, with the micro-launcher |
| `<Repo>-<tag>-windows-x64.zip` | Windows, raw |
| `<Repo>-<tag>-linux-x64-standalone.zip` | Linux, with the micro-launcher |
| `<Repo>-<tag>-linux-x64.zip` | Linux, raw |
| `<Repo>-<tag>-linux-x64.flatpak` | Linux Flatpak (`io.github.gaetanvigner.any360.<id>`), made from the raw Linux zip; required on tags on Any360 0.1.965 and later, and may be added to an earlier release (built from its published Linux zip) |

## The game icon

Every port shows the game's own icon (the XEX title image, `icons/title.png` from the pipeline's `metadata` step)
in three places, the same way in every title:

- the Windows exes: an embedded multi-size `.ico` (an `RT_GROUP_ICON` resource) in the game exe of both Windows
  packages (`cmake/any360_title_icon.cmake` at build time, from the XEX through `tools/title_icon.py`) and in the
  standalone's micro-launcher exe, the one the player clicks (Any360Catalog `package_standalone.py` copies the game
  exe's icon onto it and refuses a game exe without one);
- the window: set by Any360 from the same image;
- the top of the game README: an `<img>` of `titles/<id>/readme.json` `"icon"`, written by
  [tools/title_readme.py](../tools/title_readme.py).

## License

Every port repository has a `LICENSE` from its creation: the standard AGPL-3.0. A repository that already has
another licence keeps it (CrackdownRewrite GPL-2.0, TheSimpsonsGameRewrite GPL-3.0, Any360 BSD-3-Clause).
Third-party code keeps its own notice. The README has a License line (a `License: ...` line of `titles/<id>/readme.json`
`"legal"`, under "Legal and licence") naming the `LICENSE` file's licence.

## Catalog

A title is in the catalog (`GaetanVigner/Any360Catalog`, `catalog.json`) from its first release. Its entry has a
Windows and a Linux asset pattern (`<Repo>-*-windows-x64.zip`, `<Repo>-*-linux-x64.zip`: each picks the raw zip
only), `"glyphs"` (true/false) and `"state"` (`alpha`, `beta` or `release`).

## Before publishing

1. Build on a pushed Any360 version that is not held: a build on a version with an in-game hold is never published.
2. Windows: a launch through the title screen into gameplay, 0 errors.
3. Linux: a smoke test (start, run, stop cleanly).
4. Flatpak (tags on Any360 0.1.965 and later), on Linux or WSL with flatpak-builder and `org.freedesktop.Sdk//26.08`
   ([STEAMDECK.md](STEAMDECK.md), "Building the Flatpaks"):
   `python3 -I tools/title_flatpak.py <dist>/<Repo>-<tag>-linux-x64.zip --id <id> --name "<Game name>" --icon <bundle>/icons/title.png`,
   which writes `<Repo>-<tag>-linux-x64.flatpak` beside the zip.
5. README: `"release": {"any360": "<version> (<commit>)"}` in `titles/<id>/readme.json`, then
   `python -I tools/title_readme.py <id>` and commit the README in the game repository. A title listed on
   [PlayPorted](https://playported.com) has its page in `readme.json` `"playported"`, which adds the "Listed on
   PlayPorted" badge: add it as soon as the title is listed, and never remove it (the gate refuses a README without it).
6. `python -I tools/release_check.py <Repo> <tag> --dist <folder with the packages>` (it also checks that the
   `.flatpak` is a Flatpak bundle).

## Publishing

`gh release create <tag> <the packages> -R GaetanVigner/<Repo> --latest --title "<Game name> <tag>"` (`--latest`: the store installs
`releases/latest`, and GitHub's own pick can prefer an older date tag), then the gate on what was published:

    python -I tools/release_check.py <Repo> <tag> --work <scratch folder>

It downloads the raw and Windows zips into `--work` and refuses the release unless: the tag has the format above;
the release title is `<Game name> <tag>` with the catalog's game name;
the 4 zips (and from Any360 0.1.965 the `.flatpak`) and nothing else are there; the Windows game exe shows the tag's Any360 version (`X.Y.N\0<commit>` from
`version.cpp`, and the Linux binaries the same version and commit; `--any360 X.Y.N` when the binaries do not tell
it; a readable stamp wins over a different `--any360`); the game exe (the catalog's Windows executable) has its
icon in both Windows zips and the standalone's micro-launcher exe too; the README shows the icon; the repository
has a `LICENSE` at the tag (a legacy tag: on the default branch) and the README a License line naming its licence
(read from its text, else GitHub's license API); the release is Latest; the title is in the catalog
with the fields above and patterns that pick the raw zips. A legacy date tag is refused only on the
packages, the release title, Latest, the catalog entry and `LICENSE`; the rest is reported. The release is done once it prints `PASS`.
