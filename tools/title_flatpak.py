#!/usr/bin/env python3
"""Turns a title's raw Linux release zip into a Flatpak bundle, the same way for every port (docs/STEAMDECK.md).

    python3 -I tools/title_flatpak.py <Repo>-<tag>-linux-x64.zip --id <id> --name "<Game name>"
                                      [--icon <png> --private] [--out <folder>] [--work <folder>] [--stage-only]

Writes <out>/<Repo>-<tag>-linux-x64.flatpak (default out: the zip's folder): the app
io.github.gaetanvigner.any360.<id> on org.freedesktop.Platform 26.08, holding the zip's top folder (without lib/,
the C++ runtime the start script adds for older systems: the runtime's is newer) under /app/lib/any360-title and a
start script, /app/bin/any360-title. No game file goes in.

The start script passes --game_data_root=<the first of these folders that holds default.xex, in any case> unless the arguments
give one:
  $ANY360_GAME_DIR; $XDG_DATA_HOME/game (the sandbox's own: ~/.var/app/<app>/data/game); the title's activated
  game in Any360 Launcher's Flatpak (~/.var/app/io.github.gaetanvigner.any360launcher/data/Any360/titles/<id>/game),
  in Any360's titles folder (~/.local/share/Any360/titles/<id>/game), or in an Any360Library on removable media
  (/run/media/<user>/<volume>/Any360Library/<id>/game, /run/media/<volume>/Any360Library/<id>/game).
The game folders are read-only in the sandbox. --user_data_root is $XDG_DATA_HOME/user_data (saves, profile,
screenshots) and --log_file $XDG_DATA_HOME/logs/<exe>.log unless the arguments give them; the title runs in
$XDG_DATA_HOME (/app is read-only).

The bundle carries the title's AppStream data (its catalog, share/app-info/xmls/<app>.xml.gz), with the desktop
entry as its launchable: Discover reads it from the bundle to show and start the app.

A release bundle carries no game artwork: its desktop entry shows the stock icon, and the window gets the game's own
icon at run time from the player's disc (docs/TITLE_BUNDLE.md). --icon --private: a bundle for your own machine only,
with a PNG from your own disc (the bundle's icons/title.png, 64x64) in the desktop entry, and in Discover when 64x64 or
128x128; it is written as <Repo>-<tag>-linux-x64-private.flatpak, a name tools/release_check.py refuses in a release.
--icon without --private is refused. --stage-only writes the manifest
and its files to <work> without building (no flatpak-builder needed). Building needs flatpak-builder and
org.freedesktop.Sdk//26.08 for the user (Linux, or WSL through a login shell:
wsl -d Ubuntu-22.04 -- bash -lc 'python3 -I tools/title_flatpak.py ...').
"""
import argparse
import gzip
import json
import re
import shutil
import stat
import struct
import subprocess
import sys
import zipfile
from pathlib import Path, PurePosixPath

APP_PREFIX = 'io.github.gaetanvigner.any360.'
LAUNCHER_APP = 'io.github.gaetanvigner.any360launcher'
RUNTIME = 'org.freedesktop.Platform'
SDK = 'org.freedesktop.Sdk'
RUNTIME_VERSION = '26.08'
FLATHUB = 'https://dl.flathub.org/repo/flathub.flatpakrepo'
ZIP_NAME = re.compile(r'^(?P<repo>[A-Za-z0-9][A-Za-z0-9_.]*)-(?P<tag>v[0-9][0-9.]*)-linux-x64\.zip$')
TITLE_ID = re.compile(r'^[a-z][a-z0-9_]*$')
MARKER = '.title-flatpak'
PNG_MAGIC = b'\x89PNG\r\n\x1a\n'
FINISH_ARGS = [
    '--share=ipc',
    '--socket=wayland',
    '--socket=x11',
    '--socket=pulseaudio',
    '--device=all',
    f'--filesystem=~/.var/app/{LAUNCHER_APP}/data/Any360/titles:ro',
    '--filesystem=xdg-data/Any360/titles:ro',
    '--filesystem=/run/media:ro',
]

START_SCRIPT = """#!/bin/sh
# Starts {exe} ({name}) with its game folder, its user data folder and its log in the app's data folder
# (tools/title_flatpak.py).
here="$(dirname "$(readlink -f "$0")")"
game=
game_given=
user=
log=
for arg in "$@"; do
  case "$arg" in
    --game_data_root=*) game_given=1 ;;
    --user_data_root=*) user=given ;;
    --log_file=*) log=given ;;
  esac
done
data="${{XDG_DATA_HOME:-$HOME/.local/share}}"
has_entry() {{
  for f in "$1"/*; do
    case "${{f##*/}}" in [dD][eE][fF][aA][uU][lL][tT].[xX][eE][xX]) [ -f "$f" ] && return 0 ;; esac
  done
  return 1
}}
if [ -z "$game_given" ]; then
  for dir in "${{ANY360_GAME_DIR:-}}" "$data/game" \\
      "$HOME/.var/app/{launcher}/data/Any360/titles/{id}/game" \\
      "$HOME/.local/share/Any360/titles/{id}/game" \\
      /run/media/*/*/Any360Library/{id}/game /run/media/*/Any360Library/{id}/game; do
    if [ -n "$dir" ] && has_entry "$dir"; then game="$dir"; break; fi
  done
  if [ -z "$game" ]; then
    echo "{name}: no game folder with default.xex. Activate the game with Any360 Launcher, put the disc's files in $data/game," >&2
    echo "or pass --game_data_root=<folder> (or set ANY360_GAME_DIR) to a folder the sandbox can read." >&2
    exit 2
  fi
fi
mkdir -p "$data/logs" || exit 1
if [ -z "$log" ]; then set -- "--log_file=$data/logs/{exe}.log" "$@"; fi
if [ -z "$user" ]; then
  mkdir -p "$data/user_data" || exit 1
  set -- "--user_data_root=$data/user_data" "$@"
fi
if [ -z "$game_given" ]; then set -- "--game_data_root=$game" "$@"; fi
cd "$data" || exit 1
exec "$here/../lib/any360-title/{exe}" "$@"
"""

DESKTOP = """[Desktop Entry]
Type=Application
Name={name}
Comment={name}, recompiled and running on Any360
Exec=any360-title
{icon}Terminal=false
Categories=Game;
"""

METAINFO = """<?xml version="1.0" encoding="UTF-8"?>
<component type="desktop-application">
  <id>{app}</id>
  <name>{name}</name>
  <summary>{name}, recompiled and running on Any360 (your own game disc needed)</summary>
  <metadata_license>CC0-1.0</metadata_license>
  <description>
    <p>An unofficial port of {name} built from {repo} {tag} on Any360. It does not include the game: it starts
    with the game files activated from your own disc.</p>
  </description>
  <launchable type="desktop-id">{app}.desktop</launchable>
  <url type="homepage">https://github.com/GaetanVigner/{repo}</url>
  <content_rating type="oars-1.1"/>
</component>
"""

CATALOG_ICON_SIZES = ((64, 64), (128, 128))


def app_id(title_id):
    if not TITLE_ID.match(title_id):
        raise ValueError(f'title id {title_id!r}: lower-case letters, digits and _, starting with a letter')
    return APP_PREFIX + title_id


def parse_zip_name(name):
    """(repo, tag) of <Repo>-<tag>-linux-x64.zip."""
    m = ZIP_NAME.match(name)
    if not m:
        raise ValueError(f'{name}: not a raw Linux release zip (<Repo>-<tag>-linux-x64.zip)')
    return m.group('repo'), m.group('tag')


def zip_layout(names, top):
    """The game executable's name in a raw zip whose files are all under top/: the one <exe> with a <exe>.sh."""
    outside = [n for n in names if not n.startswith(top + '/')]
    if outside:
        raise ValueError(f'files outside {top}/: {", ".join(outside[:3])}')
    files = {PurePosixPath(n).relative_to(top).as_posix() for n in names if not n.endswith('/')}
    exes = sorted(f[:-3] for f in files if '/' not in f and f.endswith('.sh') and f[:-3] in files)
    if len(exes) != 1:
        raise ValueError(f'{top}/ must hold one <exe> with its <exe>.sh start script, found {exes or "none"}')
    return exes[0]


def is_png(data):
    return data[:8] == PNG_MAGIC and len(data) >= 24 and data[12:16] == b'IHDR'


def png_size(data):
    return struct.unpack('>II', data[16:24])


def manifest(app, exe):
    return {
        'id': app,
        'runtime': RUNTIME,
        'runtime-version': RUNTIME_VERSION,
        'sdk': SDK,
        'command': 'any360-title',
        'appstream-compose': False,
        'finish-args': FINISH_ARGS,
        'modules': [{
            'name': 'any360-title',
            'buildsystem': 'simple',
            'build-options': {'no-debuginfo': True, 'strip': False},
            'build-commands': [
                'mkdir -p /app/lib/any360-title',
                'cp -R title/. /app/lib/any360-title/',
                f'chmod 755 /app/lib/any360-title/{exe}',
                'install -Dm755 any360-title -t /app/bin',
                f'install -Dm644 {app}.desktop -t /app/share/applications',
                f'install -Dm644 {app}.metainfo.xml -t /app/share/metainfo',
                f'if [ -f icon.png ]; then install -Dm644 icon.png /app/share/icons/hicolor/$(cat icon.size)/apps/{app}.png; fi',
                f'install -Dm644 {app}.xml.gz -t /app/share/app-info/xmls',
                f'if [ -f icon.png ]; then install -Dm644 icon.png /app/share/app-info/icons/flatpak/$(cat icon.size)/{app}.png; fi',
            ],
            'sources': [{'type': 'dir', 'path': 'stage'}],
        }],
    }


def stage(zip_path, title_id, name, icon, work):
    """Writes <work>/<app>.json and <work>/stage/; returns (app, repo, tag, exe)."""
    repo, tag = parse_zip_name(zip_path.name)
    app = app_id(title_id)
    top = f'{repo}-{tag}'
    icon_data = None
    if icon:
        icon_data = Path(icon).read_bytes()
        if not is_png(icon_data):
            raise ValueError(f'{icon}: not a PNG')
    if '\n' in name or '\r' in name:
        raise ValueError('the name is one line')
    if work.exists():
        if not (work / MARKER).is_file():
            raise ValueError(f'{work} exists and is not a folder this tool made: choose another --work')
        shutil.rmtree(work)
    files = work / 'stage' / 'title'
    files.mkdir(parents=True)
    write_lf(work / MARKER, '')
    with zipfile.ZipFile(zip_path) as z:
        infos = z.infolist()
        exe = zip_layout([i.filename for i in infos], top)
        for info in infos:
            rel = PurePosixPath(info.filename).relative_to(top)
            if info.is_dir() or rel.parts[0] == 'lib' or rel.as_posix() == exe + '.sh':
                continue
            if '..' in rel.parts or rel.is_absolute():
                raise ValueError(f'{info.filename}: path leaves the folder')
            dest = files.joinpath(*rel.parts)
            dest.parent.mkdir(parents=True, exist_ok=True)
            with z.open(info) as src, open(dest, 'wb') as out:
                shutil.copyfileobj(src, out, 1 << 20)
            mode = (info.external_attr >> 16) & 0o777
            if mode:
                dest.chmod(mode | stat.S_IRUSR | stat.S_IWUSR)
    st = work / 'stage'
    write_lf(st / 'any360-title',
             START_SCRIPT.format(exe=exe, name=sh_quoted(name), id=title_id, launcher=LAUNCHER_APP))
    write_lf(st / f'{app}.desktop',
             DESKTOP.format(name=name, icon=f'Icon={app}\n' if icon_data else ''))
    metainfo = METAINFO.format(app=app, name=xml_text(name), repo=repo, tag=tag)
    write_lf(st / f'{app}.metainfo.xml', metainfo)
    size = None
    if icon_data:
        (st / 'icon.png').write_bytes(icon_data)
        size = png_size(icon_data)
        write_lf(st / 'icon.size', f'{size[0]}x{size[1]}')
    (st / f'{app}.xml.gz').write_bytes(
        gzip.compress(catalog(metainfo, app, size if size in CATALOG_ICON_SIZES else 'stock' if size else None).encode(), mtime=0))
    write_lf(work / f'{app}.json', json.dumps(manifest(app, exe), indent=2) + '\n')
    return app, repo, tag, exe


def catalog(metainfo, app, icon):
    """The AppStream catalog of one component (share/app-info/xmls/<app>.xml.gz), which flatpak build-bundle puts
    in the bundle: the metainfo's component and its Flatpak ref, with icon (w, h) the cached icon of that size,
    'stock' the installed theme icon, None no icon."""
    lines = metainfo.split('\n')
    if not lines[0].startswith('<?xml') or metainfo.count('</component>') != 1:
        raise ValueError('the metainfo is one <component> after the XML declaration')
    extra = [f'  <bundle type="flatpak">app/{app}/x86_64/master</bundle>']
    if icon == 'stock':
        extra.append(f'  <icon type="stock">{app}</icon>')
    elif icon:
        w, h = icon
        extra.append(f'  <icon type="cached" width="{w}" height="{h}">{app}.png</icon>')
    body = '\n'.join(lines[1:]).replace('</component>', '\n'.join(extra) + '\n</component>')
    component = '\n'.join('  ' + l if l else l for l in body.rstrip('\n').split('\n'))
    return f'{lines[0]}\n<components version="0.14" origin="{app}">\n{component}\n</components>\n'


def write_lf(path, text):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def sh_quoted(text):
    """text for the inside of a double-quoted sh string."""
    return re.sub(r'([\\"$`])', r'\\\1', text)


def xml_text(text):
    return text.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


def build(work, app, bundle):
    for tool in ('flatpak-builder', 'flatpak'):
        if not shutil.which(tool):
            raise RuntimeError(f'{tool} not found: install flatpak-builder and {SDK}//{RUNTIME_VERSION} (docs/STEAMDECK.md)')
    subprocess.run(['flatpak-builder', '--user', '--force-clean', '--disable-rofiles-fuse',
                    f'--install-deps-from=flathub', f'--state-dir={work / ".flatpak-builder"}',
                    f'--repo={work / "repo"}', str(work / 'build'), f'{app}.json'], cwd=work, check=True)
    subprocess.run(['flatpak', 'build-bundle', f'--runtime-repo={FLATHUB}', str(work / 'repo'), str(bundle), app],
                   check=True)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('zip', type=Path)
    p.add_argument('--id', required=True, help="the title's short id (titles/<id>, the catalog's id)")
    p.add_argument('--name', required=True, help="the game's name (the catalog's title)")
    p.add_argument('--icon', help="a PNG from your own disc for the desktop entry (needs --private)")
    p.add_argument('--private', action='store_true', help='a bundle for your own machine, never published')
    p.add_argument('--out', type=Path)
    p.add_argument('--work', type=Path)
    p.add_argument('--stage-only', action='store_true')
    a = p.parse_args(argv)
    if a.icon and not a.private:
        print('error: --icon puts the game\'s artwork in the bundle: only with --private (a bundle never published)',
              file=sys.stderr)
        return 2
    try:
        repo, tag = parse_zip_name(a.zip.name)
        work = a.work or a.zip.parent / f'{repo}-{tag}-flatpak'
        app, repo, tag, exe = stage(a.zip, a.id, a.name, a.icon, work)
        print(f'{app}: {repo} {tag}, /app/lib/any360-title/{exe}, staged in {work}')
        if a.stage_only:
            return 0
        out = a.out or a.zip.parent
        out.mkdir(parents=True, exist_ok=True)
        bundle = out / f'{repo}-{tag}-linux-x64{"-private" if a.private else ""}.flatpak'
        build(work, app, bundle.resolve())
        print(f'{bundle} ({bundle.stat().st_size / 1e6:.1f} MB)')
        return 0
    except (ValueError, RuntimeError, OSError, zipfile.BadZipFile, subprocess.CalledProcessError) as e:
        print(f'error: {e}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
