#!/usr/bin/env python3
"""Checks a game release against the release rule (docs/RELEASE.md) before it is marked done.

    python -I tools/release_check.py <Repo> <tag> --work <folder>        the published release (gh; the Windows and
                                                                          raw zips are downloaded into <folder>)
    python -I tools/release_check.py <Repo> <tag> --dist <folder>        the zips in a local folder, before publishing
    options: --any360 <X.Y.N>   the Any360 version the build shows, when the binaries do not tell it
             --readme <file>    the title's README (default: the repository's, from GitHub)
             --catalog <file>   a local catalog.json (default: GaetanVigner/Any360Catalog's, from GitHub)
             --inspect          read the binaries for a legacy (date) tag too (reported, never refused)

A release passes when:
- its tag is v<Any360 version>.<iteration> (v0.1.847.1: the first release on Any360 0.1.847, .2 a re-release on the
  same version). Date tags up to v2026.12.15 are legacy: only the packages, the Latest flag, the catalog entry and
  LICENSE are refused (and a held version, when --inspect reads it); the rest is reported;
- it has exactly its packages, no other file: <Repo>-<tag>-windows-x64-standalone.zip, <Repo>-<tag>-windows-x64.zip,
  <Repo>-<tag>-linux-x64-standalone.zip and <Repo>-<tag>-linux-x64.zip, and from Any360 0.1.965 (the tag's version,
  where tools/title_flatpak.py exists) <Repo>-<tag>-linux-x64.flatpak too; with --dist, the .flatpak is a Flatpak
  bundle (its file starts with "flatpak\0");
- the Any360 version the build shows is the tag's: the game exe of the Windows raw zip holds version.cpp's
  "X.Y.N\\0<commit>\\0", and the Linux raw zip's binaries hold the same version and commit (or --any360);
- no game artwork in the packages: the game exe of both Windows zips and the standalone's micro-launcher exe do not
  carry the game's title image (the bundle's icons/title.png, or --title-icon: its PNG, or any icon entry
  tools/title_icon.py makes of it, found in the exe's bytes); the README shows no docs/icon.png and readme.json has no
  "icon". The game's icon comes from the player's disc at run time (docs/TITLE_BUNDLE.md);
- the repository has a LICENSE file at the tag (the default branch for a legacy tag or a tag not pushed yet), and
  the README a License line ("## License" or a line starting with "License") naming that file's license (AGPL-3.0
  for a new port; a repository's existing license, GPL-2.0, GPL-3.0, BSD-3-Clause..., stays);
- its Any360 version (the tag's; a legacy tag: the one the build shows) is not held (tools/release_holds.json), or
  every zip read ships <game exe>.toml next to the game exe with the hold's override line;
- the published release is the repository's Latest (the launcher's store installs releases/latest);
- its title is in the catalog, each catalog asset pattern (the store's download) picks the raw zip of its OS, and
  the entry has "glyphs" (true/false), "state" (alpha, beta or release) and a Windows and a Linux pattern.

Exit code 0 when it passes, 1 when it does not; every problem is printed.
"""
import argparse
import json
import re
import struct
import subprocess
import sys
import zipfile
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parent.parent
OWNER = 'GaetanVigner'
CATALOG_REPO = f'{OWNER}/Any360Catalog'
NEW_TAG = re.compile(r'^v(\d+\.\d+\.\d+)\.([1-9]\d*)$')
LEGACY_TAG = re.compile(r'^v(\d{4})\.(\d{2})\.(\d{2})$')
LEGACY_LAST = (2026, 12, 15)
STATES = ('alpha', 'beta', 'release')
PACKAGES = ('windows-x64-standalone', 'windows-x64', 'linux-x64-standalone', 'linux-x64')
FLATPAK = 'linux-x64'
FLATPAK_SINCE = '0.1.965'
FLATPAK_MAGIC = b'flatpak\0'
RAW = {'windows': 'windows-x64', 'linux': 'linux-x64'}
WINDOWS = ('windows-x64', 'windows-x64-standalone')
# version.cpp's two strings as MSVC lays them out: "0.1.810\0" then the commit "08b8b750\0".
VERSION_STAMP = re.compile(rb'(?<![0-9.])(\d+\.\d+\.\d+)\x00{1,8}([0-9a-f]{7,40})\x00')
RT_GROUP_ICON = 14
HOLDS = Path(__file__).resolve().parent / 'release_holds.json'
LICENSE_FILE = re.compile(r'^(LICENSE|LICENCE|COPYING)(\.md|\.txt)?$', re.IGNORECASE)
README_LICENSE = re.compile(r'^[ \t]*(#+[ \t]*)?(\*\*)?Licen[cs]e\b', re.IGNORECASE | re.MULTILINE)
# SPDX id -> (how its text starts or reads, how a README names it)
LICENSES = {
    'AGPL-3.0': (r'GNU AFFERO GENERAL PUBLIC LICENSE\s+Version 3',
                 r'AGPL[- ]?v?3|Affero General Public License,?\s+(v|version\s*)?3'),
    'GPL-3.0': (r'(?<!AFFERO )(?<!LESSER )GNU GENERAL PUBLIC LICENSE\s+Version 3',
                r'(?<![AL])GPL[- ]?v?3|(?<!Affero )(?<!Lesser )GNU General Public License,?\s+(v|version\s*)?3'),
    'GPL-2.0': (r'(?<!LESSER )GNU GENERAL PUBLIC LICENSE\s+Version 2',
                r'(?<![AL])GPL[- ]?v?2|(?<!Lesser )GNU General Public License,?\s+(v|version\s*)?2'),
    'LGPL-3.0': (r'GNU LESSER GENERAL PUBLIC LICENSE\s+Version 3', r'LGPL[- ]?v?3|Lesser General Public License'),
    'BSD-3-Clause': (r'Neither the name of', r'BSD[- ]?3|3-Clause BSD|BSD 3-Clause'),
    'MIT': (r'Permission is hereby granted, free of charge', r'\bMIT\b'),
    'PolyForm-Noncommercial-1.0.0': (r'PolyForm Noncommercial', r'PolyForm Noncommercial'),
}


def license_of(text):
    """The SPDX id of a LICENSE text, or None."""
    for spdx, (body, _) in LICENSES.items():
        if re.search(body, text or ''):
            return spdx
    return None


def readme_license_section(readme):
    """The README's License heading or line and what follows it up to the next heading."""
    m = README_LICENSE.search(readme)
    if not m:
        return None
    rest = readme[m.start():]
    end = re.search(r'\n#', rest[1:])
    return rest[:end.start() + 1] if end else rest


def names_license(section, spdx):
    pattern = LICENSES.get(spdx, (None, r'(?<![\w-])' + re.escape(spdx) + r'(?!\w)'))[1]
    return re.search(pattern, section, re.IGNORECASE) is not None


def tag_kind(tag):
    """('new', any360 version), ('legacy', None) or (None, reason)."""
    m = NEW_TAG.match(tag)
    if m:
        return 'new', m.group(1)
    m = LEGACY_TAG.match(tag)
    if m:
        if tuple(int(g) for g in m.groups()) <= LEGACY_LAST:
            return 'legacy', None
        return None, f'date tag {tag} after v2026.12.15: tag it v<Any360 version>.<iteration> (v0.1.847.1)'
    return None, f'tag {tag} is not v<Any360 version>.<iteration> (v0.1.847.1)'


def version_key(version):
    return tuple(int(p) for p in version.split('.'))


def asset_name(repo, tag, package):
    return f'{repo}-{tag}-{package}.zip'


def flatpak_name(repo, tag):
    return f'{repo}-{tag}-{FLATPAK}.flatpak'


def needs_flatpak(tag):
    """True when the release carries the title's Flatpak: a new tag on Any360 FLATPAK_SINCE or later."""
    kind, version = tag_kind(tag)
    return kind == 'new' and version_key(version) >= version_key(FLATPAK_SINCE)


def release_assets(repo, tag):
    """Every file the release is made of."""
    return [asset_name(repo, tag, p) for p in PACKAGES] + ([flatpak_name(repo, tag)] if needs_flatpak(tag) else [])


def is_flatpak_bundle(path):
    with open(path, 'rb') as f:
        return f.read(len(FLATPAK_MAGIC)) == FLATPAK_MAGIC


def optional_assets(repo, tag):
    """Files a release may carry without needing them: the Flatpak added to a release made before FLATPAK_SINCE."""
    return [] if needs_flatpak(tag) else [flatpak_name(repo, tag)]


def check_assets(repo, tag, names):
    want = release_assets(repo, tag)
    have = list(names)
    errors = [f'missing asset {n}' for n in want if n not in have]
    errors += [f'unexpected asset {n} (a release is exactly its {len(want)} packages)'
               for n in sorted(set(have) - set(want) - set(optional_assets(repo, tag)))]
    errors += [f'asset {n} listed twice' for n in want if have.count(n) > 1]
    return errors


# ---- what the binaries show --------------------------------------------------------------------------------------

def stamps(data):
    """The distinct (version, commit) pairs version.cpp left in a Windows binary."""
    return {(m.group(1).decode(), m.group(2).decode()) for m in VERSION_STAMP.finditer(data)}


def title_image_needles(png):
    """The byte strings an exe carrying the title image holds: the PNG itself and every icon entry
    tools/title_icon.py makes of it (the .ico of cmake/any360_title_icon.cmake, copied as it is by Any360Catalog's
    exe_icon.py)."""
    if not png:
        return []
    if str(Path(__file__).resolve().parent) not in sys.path:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
    import title_icon
    ico = title_icon.make_ico(png)
    count = struct.unpack_from('<H', ico, 4)[0]
    entries = [struct.unpack_from('<II', ico, 6 + 16 * i + 8) for i in range(count)]
    return [png] + [ico[offset:offset + length] for length, offset in entries]


def carries(data, needles):
    """True when data holds one of needles, None when there is nothing to look for."""
    if not needles:
        return None
    return any(n in data for n in needles)


def bundle_title_icon(title_id):
    """The title bundle's icons/title.png (docs/TITLE_BUNDLE.md), None when there is none."""
    import os
    home = os.environ.get('ANY360_HOME')
    if home:
        root = Path(home)
    elif sys.platform == 'win32' and os.environ.get('LOCALAPPDATA'):
        root = Path(os.environ['LOCALAPPDATA']) / 'Any360'
    else:
        root = Path(os.environ.get('XDG_DATA_HOME') or Path.home() / '.local' / 'share') / 'Any360'
    path = root / 'titles' / str(title_id) / 'icons' / 'title.png'
    return path.read_bytes() if title_id and path.is_file() else None


def has_group_icon(data):
    """True when a PE image has an RT_GROUP_ICON entry in its resource directory; None when it is not a PE."""
    try:
        if data[:2] != b'MZ':
            return None
        pe = struct.unpack_from('<I', data, 0x3C)[0]
        if data[pe:pe + 4] != b'PE\0\0':
            return None
        sections, optional_size = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
        optional = pe + 24
        magic = struct.unpack_from('<H', data, optional)[0]
        directories = optional + (112 if magic == 0x20B else 96)
        rva, size = struct.unpack_from('<II', data, directories + 2 * 8)
        if not rva or not size:
            return False
        table = optional + optional_size
        for i in range(sections):
            _, vsize, vaddr, raw_size, raw_ptr = struct.unpack_from('<8sIIII', data, table + 40 * i)
            if vaddr <= rva < vaddr + max(vsize, raw_size):
                root = raw_ptr + (rva - vaddr)
                named, ids = struct.unpack_from('<HH', data, root + 12)
                for e in range(named, named + ids):
                    if struct.unpack_from('<I', data, root + 16 + 8 * e)[0] == RT_GROUP_ICON:
                        return True
                return False
        return False
    except struct.error:
        return None


def game_exe(z, exe):
    """The game's exe in a zip: <top>/<exe> in the raw zip, <top>/games/<id>/build/<exe> in the standalone one."""
    members = [n for n in z.namelist() if n.split('/')[-1] == exe]
    members.sort(key=lambda n: ('/games/' not in n, len(n)))
    return members[0] if members else None


def read_binaries(zips, exe, title_png=None):
    """{zip name: {'exe': member, 'icon': bool|None, 'title_image': bool|None, 'stamps': set,
    'launchers': {exe: title_image bool|None}, 'data': [member bytes of the raw Linux zip]}}; title_image None: no
    title image to look for."""
    needles = title_image_needles(title_png)
    out = {}
    for path in zips:
        path = Path(path)
        info = {'exe': None, 'icon': None, 'title_image': None, 'stamps': set(), 'blobs': [], 'launchers': {},
                'configs': {}}
        out[path.name] = info
        if not zipfile.is_zipfile(path):
            info['bad'] = True
            continue
        with zipfile.ZipFile(path) as z:
            if 'windows' in path.name:
                member = game_exe(z, exe) if exe else None
                info['exe'] = member
                if member:
                    data = z.read(member)
                    info['icon'] = has_group_icon(data)
                    info['title_image'] = carries(data, needles)
                    info['stamps'] = stamps(data)
                tops = [n for n in z.namelist() if n.count('/') == 1 and n.lower().endswith('.exe') and n != member]
                info['launchers'] = {n: carries(z.read(n), needles) for n in tops}
                if member:
                    config = member[:-len(PurePosixPath(member).suffix)] + '.toml'
                    if config in z.namelist():
                        info['configs'][config] = z.read(config).decode('utf-8', 'replace')
            else:
                stem = PurePosixPath(exe or '').stem
                for n in z.namelist():
                    if stem and n.count('/') == 1 and n.split('/')[-1] == f'{stem}.toml':
                        info['configs'][n] = z.read(n).decode('utf-8', 'replace')
                for i in z.infolist():
                    leaf = i.filename.split('/')[-1]
                    if not i.is_dir() and i.file_size > 4096 and ('.' not in leaf or leaf.endswith('.so')):
                        info['blobs'].append(z.read(i))
    return out


def shown_version(binaries, repo, tag):
    """(version, errors, notes): the version the Windows exe shows, confirmed in the Linux binaries."""
    windows = binaries.get(asset_name(repo, tag, 'windows-x64'))
    if not windows or not windows['exe']:
        return None, ['no Windows game exe to read the Any360 version from: pass --any360 <X.Y.N>'], []
    pairs = windows['stamps']
    if len(pairs) != 1:
        found = ', '.join(f'{v} ({c})' for v, c in sorted(pairs)) or 'none'
        return None, [f'{windows["exe"]}: Any360 version stamps found: {found}; pass --any360 <the version the window '
                      'title shows>'], []
    (version, commit), = pairs
    notes = [f'{windows["exe"]} shows Any360 {version} ({commit})']
    errors = []
    linux = binaries.get(asset_name(repo, tag, 'linux-x64'))
    if linux is not None:
        word, hash_ = b'\0' + version.encode() + b'\0', commit.encode()
        if any(word in blob and hash_ in blob for blob in linux['blobs']):
            notes.append(f'the Linux build shows the same version and commit')
        else:
            errors.append(f'the Linux build does not show Any360 {version} ({commit}): built from another revision?')
    return version, errors, notes


def given_version(given, read, errors, notes):
    """--any360: used when the binaries tell no version; a version they do tell must be the same."""
    given = given.lstrip('v')
    if read is not None and read != given:
        return read, errors + [f'--any360 {given} but the build shows Any360 {read}'], notes
    return given, [e for e in errors if '--any360' not in e], notes + [f'Any360 version given: {given}']


# ---- README and catalog ------------------------------------------------------------------------------------------

def readme_shows_title_icon(readme):
    """True when the README shows a docs/icon.png (the XEX title image earlier versions of tools/title_readme.py put
    at its top)."""
    return re.search(r'<img\b[^>]*\bsrc\s*=\s*["\'][^"\']*\bicon\.png["\']', readme) is not None


def asset_matches(pattern, name):
    """The launcher's Catalog.AssetMatches: '*' is any text, the rest literal, case ignored."""
    return re.fullmatch(re.escape(pattern).replace(r'\*', '.*'), name, re.IGNORECASE) is not None


def catalog_entry(catalog, full_repo):
    return next((t for t in catalog.get('titles', []) if str(t.get('repo', '')).lower() == full_repo.lower()), None)


def check_catalog(entry, full_repo, tag, names):
    """(hard errors, soft errors) of the title's catalog entry against the release."""
    if entry is None:
        return [f'{full_repo} is not in the catalog ({CATALOG_REPO} catalog.json): add the title with its first '
                'release'], []
    hard, soft = [], []
    if not isinstance(entry.get('glyphs'), bool):
        soft.append(f'catalog entry {entry.get("id")}: "glyphs" (true/false) missing')
    if entry.get('state') not in STATES:
        soft.append(f'catalog entry {entry.get("id")}: "state" ({"/".join(STATES)}) missing or wrong: '
                    f'{entry.get("state")!r}')
    repo = full_repo.split('/')[-1]
    for os_name, package in RAW.items():
        patterns = [a.get('name', '') for a in entry.get('assets', []) if a.get('os') == os_name]
        if not patterns:
            soft.append(f'catalog entry {entry.get("id")}: no {os_name} asset pattern')
        raw = asset_name(repo, tag, package)
        for pattern in patterns:
            picked = [n for n in names if asset_matches(pattern, n)]
            if picked != [raw]:
                hard.append(f'catalog {os_name} pattern {pattern} picks {picked or "nothing"}, not {raw}')
    return hard, soft


def release_title(entry, tag):
    """The release title a tag gets: the catalog's game name, a space, the tag."""
    return f'{entry["title"]} {tag}' if entry and entry.get('title') else None


def check_title(entry, tag, title):
    if title is None:
        return []
    expected = release_title(entry, tag)
    if expected is None:
        return ['release title not checked: the catalog entry has no "title" (the game name)']
    if title != expected:
        return [f'the release title is "{title}", not "{expected}" (<Game name> <tag>): '
                f'gh release edit {tag} --title "{expected}"']
    return []


def windows_exe(entry):
    for e in (entry or {}).get('executable', []):
        if e.get('os') == 'windows':
            return e.get('path', '').split('/')[-1]
    return None


# ---- the check -----------------------------------------------------------------------------------------------------

def holds_on(version, holds):
    """The holds whose ranges hold version."""
    out = []
    for hold in holds or []:
        for low, high, *_ in hold.get('ranges', []):
            if version_key(low) <= version_key(version) and (high is None or version_key(version) <= version_key(high)):
                out.append(hold)
                break
    return out


def overrides(config, line):
    """True when a TOML text sets the override line (key = value, comments and spacing aside)."""
    key, value = (part.strip() for part in line.split('=', 1))
    return re.search(rf'^[ \t]*{re.escape(key)}[ \t]*=[ \t]*{re.escape(value)}[ \t]*(#.*)?$', config, re.MULTILINE) is not None


def check_holds(version, holds, binaries):
    """(errors, notes): a release on a held Any360 version passes only when every zip read ships the override."""
    errors, notes = [], []
    for hold in holds_on(version, holds):
        what = f'Any360 {version} is held ({hold["name"]}: {hold["reason"]})'
        if not binaries:
            errors.append(f'{what}; the zips were not read to look for the override (pass --work)')
            continue
        missing = [name for name, info in sorted(binaries.items())
                   if not any(overrides(text, hold['override']) for text in info.get('configs', {}).values())]
        if missing:
            errors += [f'{what}: {name} ships no <game exe>.toml with "{hold["override"]}"' for name in missing]
        else:
            notes.append(f'{what}; every zip read ships "{hold["override"]}"')
    return errors, notes


def check(repo, tag, names, catalog, *, shown=None, version_errors=(), version_notes=(), binaries=None, latest=None,
          readme=None, readme_cfg=None, license_files=None, license_ref=None, license_id=None, holds=(), title=None):
    """(errors, notes) for one release.

    shown: the Any360 version the build shows (None: not read); binaries: read_binaries() of the Windows zips (None:
    not read); latest: the repository's Latest tag (None: not asked, a local dist); readme / readme_cfg: the README
    text and titles/<id>/readme.json (None: not read); license_files: the repository's root file names at license_ref
    (None: not read); license_id: the SPDX id of the LICENSE file's text (None: not recognised); title: the release's
    title (None: not read, a local dist)."""
    full_repo = repo if '/' in repo else f'{OWNER}/{repo}'
    repo = full_repo.split('/')[-1]
    kind, detail = tag_kind(tag)
    hard, soft, notes = [], [], list(version_notes)
    if kind is None:
        hard.append(detail)
    hard += check_assets(repo, tag, names)
    if latest is not None and latest != tag:
        hard.append(f'{tag} is not the Latest release ({latest or "none"}): publish with --latest')

    entry = catalog_entry(catalog, full_repo)
    cat_hard, cat_soft = check_catalog(entry, full_repo, tag, names)
    hard += cat_hard
    soft += cat_soft
    hard += check_title(entry, tag, title)

    soft += list(version_errors)
    if kind == 'new' and shown is None and not version_errors:
        soft.append('the Any360 version the build shows was not read')
    if kind == 'new' and shown is not None and shown != detail:
        soft.append(f'tag {tag} is for Any360 {detail} but the build shows Any360 {shown}')

    exe = windows_exe(entry)
    for package in WINDOWS:
        name = asset_name(repo, tag, package)
        info = (binaries or {}).get(name)
        if name not in names:
            continue
        if info is None:
            soft.append(f'{name}: game artwork in the exe not checked (zip not read)')
        elif info.get('bad'):
            soft.append(f'{name}: not a zip file')
        elif not info['exe']:
            soft.append(f'{name}: no game exe {exe or "(no Windows executable in the catalog)"}')
        elif info.get('title_image') is True:
            hard.append(f"{name}: {info['exe']} carries the game's title image, official artwork from the disc "
                        '(build without -DANY360_EMBED_TITLE_ICON=ON)')
        elif info.get('title_image') is None:
            soft.append(f"{name}: {info['exe']} not compared with the game's title image (no bundle icons/title.png: "
                        'extract it from the disc, or pass --title-icon)')
        else:
            notes.append(f"{name}: {info['exe']} carries no game artwork")
        if package == 'windows-x64-standalone' and info is not None and not info.get('bad'):
            if not info.get('launchers'):
                soft.append(f'{name}: no micro-launcher exe at the top of the zip')
            for launcher, title_image in info.get('launchers', {}).items():
                if title_image is True:
                    hard.append(f"{name}: micro-launcher {launcher} carries the game's title image (official artwork)")
                elif title_image is None:
                    soft.append(f"{name}: micro-launcher {launcher} not compared with the game's title image")
                else:
                    notes.append(f'{name}: micro-launcher {launcher} carries no game artwork')

    if readme_cfg is not None and 'icon' in readme_cfg:
        hard.append('titles/<id>/readme.json has "icon": no game artwork in a README')
    if readme is None:
        soft.append('README not checked for game artwork (README not found)')
    elif readme_shows_title_icon(readme):
        hard.append("the README shows docs/icon.png, the game's title image (python -I tools/title_readme.py <id> "
                    'removes it)')
    if readme is not None and readme_cfg and readme_cfg.get('playported'):
        if f'(https://playported.com/badge.svg)]({readme_cfg["playported"]})' in readme:
            notes.append('the README has its PlayPorted badge')
        else:
            soft.append(f'the README has lost its PlayPorted badge ({readme_cfg["playported"]})')

    where = (' on the default branch' if license_ref == 'the default branch' else f' at {license_ref}') if license_ref else ''
    if license_files is None:
        hard.append(f'LICENSE not checked{where}')
    else:
        found = [n for n in license_files if LICENSE_FILE.match(n)]
        if found:
            notes.append(f'{found[0]}{where}')
        else:
            hard.append(f'{full_repo} has no LICENSE file{where} (AGPL-3.0 for a new port)')
    section = readme_license_section(readme) if readme is not None else None
    if readme is not None and section is None:
        soft.append('the README has no License line (a "## License" heading or a line starting with "License")')
    elif section is not None and license_files is not None and any(LICENSE_FILE.match(n) for n in license_files):
        if license_id is None:
            soft.append("the LICENSE file's license is not recognised: the README License line is not checked")
        elif not names_license(section, license_id):
            soft.append(f'the README License line does not name {license_id}, the LICENSE file\'s license')
        else:
            notes.append(f'LICENSE is {license_id}, and the README says so')

    version = detail if kind == 'new' else shown
    if version:
        hold_errors, hold_notes = check_holds(version, holds, binaries)
        hard += hold_errors
        notes += hold_notes
    elif holds:
        notes.append('held Any360 versions not checked: the version was not read (--inspect --work <folder>)')

    if kind == 'legacy':
        notes.insert(0, f'legacy date tag {tag}: only the packages, Latest, the catalog entry and LICENSE are refused')
        return hard, notes + [f'legacy, not refused: {s}' for s in soft]
    return hard + soft, notes


def gh(*args):
    result = subprocess.run(['gh', *args], capture_output=True, text=True, encoding='utf-8')
    if result.returncode:
        raise SystemExit(f'gh {" ".join(args)}: {result.stderr.strip()}')
    return result.stdout


def load_catalog(path):
    if path:
        return json.loads(Path(path).read_text(encoding='utf-8'))
    return json.loads(gh('api', f'repos/{CATALOG_REPO}/contents/catalog.json', '-H', 'Accept: application/vnd.github.raw'))


def load_readme(path, full_repo):
    if path:
        return Path(path).read_text(encoding='utf-8')
    result = subprocess.run(['gh', 'api', f'repos/{full_repo}/readme', '-H', 'Accept: application/vnd.github.raw'],
                            capture_output=True, text=True, encoding='utf-8')
    return result.stdout if result.returncode == 0 else None


def license_spdx(full_repo, ref, files):
    """The SPDX id of the repository's LICENSE at ref: from its text, else from GitHub's license API."""
    name = next((n for n in files or [] if LICENSE_FILE.match(n)), None)
    if not name:
        return None
    query = f'?ref={ref}' if ref and ref != 'the default branch' else ''
    result = subprocess.run(['gh', 'api', f'repos/{full_repo}/contents/{name}{query}', '-H',
                             'Accept: application/vnd.github.raw'], capture_output=True, text=True, encoding='utf-8')
    spdx = license_of(result.stdout) if result.returncode == 0 else None
    if spdx:
        return spdx
    result = subprocess.run(['gh', 'api', f'repos/{full_repo}/license{query}', '-q', '.license.spdx_id'],
                            capture_output=True, text=True, encoding='utf-8')
    found = result.stdout.strip() if result.returncode == 0 else ''
    return found if found and found != 'NOASSERTION' else None


def root_files(full_repo, ref):
    """(names at the repository's root at ref, the ref used): the tag, else the default branch (a tag not pushed yet)."""
    for r in (ref, None):
        path = f'repos/{full_repo}/contents' + (f'?ref={r}' if r else '')
        result = subprocess.run(['gh', 'api', path, '-q', '.[].name'], capture_output=True, text=True, encoding='utf-8')
        if result.returncode == 0:
            return result.stdout.split(), r or 'the default branch'
    return None, ref


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('repo', help='CrackdownRewrite or GaetanVigner/CrackdownRewrite')
    parser.add_argument('tag')
    parser.add_argument('--dist', type=Path, help='check the zips in this folder instead of the published release')
    parser.add_argument('--work', type=Path, help='folder the published zips are downloaded to, to read the binaries')
    parser.add_argument('--any360', help='the Any360 version the build shows (X.Y.N), instead of reading the binaries')
    parser.add_argument('--readme', type=Path, help="the title's README (default: the repository's on GitHub)")
    parser.add_argument('--catalog', type=Path, help='a local catalog.json')
    parser.add_argument('--inspect', action='store_true', help='read the binaries for a legacy tag too')
    parser.add_argument('--title-icon', type=Path,
                        help="the game's title image to look for in the exes (default: the bundle's icons/title.png)")
    args = parser.parse_args(argv)
    full_repo = args.repo if '/' in args.repo else f'{OWNER}/{args.repo}'
    repo = full_repo.split('/')[-1]
    kind, _ = tag_kind(args.tag)
    catalog = load_catalog(args.catalog)
    entry = catalog_entry(catalog, full_repo)

    latest, title = None, None
    bundle_errors = []
    if args.dist:
        names = sorted(p.name for p in args.dist.iterdir() if p.is_file() and p.name.startswith(f'{repo}-{args.tag}-'))
        flatpak = flatpak_name(repo, args.tag)
        if flatpak in names and not is_flatpak_bundle(args.dist / flatpak):
            bundle_errors.append(f'{flatpak} is not a Flatpak bundle (tools/title_flatpak.py makes it)')
    else:
        release = json.loads(gh('release', 'view', args.tag, '-R', full_repo, '--json', 'assets,name'))
        names = [a['name'] for a in release['assets']]
        title = release['name']
        listed = json.loads(gh('release', 'list', '-R', full_repo, '--json', 'tagName,isLatest', '-L', '100'))
        latest = next((r['tagName'] for r in listed if r['isLatest']), '')

    binaries, shown, version_errors, version_notes = None, None, [], []
    if kind == 'new' or args.inspect:
        wanted = [asset_name(repo, args.tag, p) for p in ('windows-x64', 'windows-x64-standalone', 'linux-x64')]
        wanted = [n for n in wanted if n in names]
        if args.dist:
            folder = args.dist
        elif args.work:
            folder = args.work
            folder.mkdir(parents=True, exist_ok=True)
            for n in wanted:
                gh('release', 'download', args.tag, '-R', full_repo, '-p', n, '-D', str(folder), '--clobber')
        else:
            folder = None
            version_errors = ['the binaries are read from the zips: pass --work <folder>']
        if folder:
            title_png = (args.title_icon.read_bytes() if args.title_icon
                         else bundle_title_icon(entry.get('id') if entry else None))
            binaries = read_binaries([folder / n for n in wanted], windows_exe(entry), title_png)
            shown, version_errors, version_notes = shown_version(binaries, repo, args.tag)
    if args.any360:
        shown, version_errors, version_notes = given_version(args.any360, shown, version_errors, version_notes)

    readme_cfg = None
    if entry and (ROOT / 'titles' / str(entry.get('id')) / 'readme.json').exists():
        readme_cfg = json.loads((ROOT / 'titles' / entry['id'] / 'readme.json').read_text(encoding='utf-8'))
    # a legacy tag's commit cannot gain a LICENSE: its repository's default branch has to have one
    license_files, license_ref = root_files(full_repo, args.tag if kind == 'new' else None)
    errors, notes = check(full_repo, args.tag, names, catalog, shown=shown, version_errors=version_errors,
                          version_notes=version_notes, binaries=binaries, latest=latest,
                          readme=load_readme(args.readme, full_repo), readme_cfg=readme_cfg,
                          license_files=license_files, license_ref=license_ref,
                          license_id=license_spdx(full_repo, license_ref, license_files),
                          holds=json.loads(HOLDS.read_text(encoding='utf-8'))['holds'], title=title)
    errors = bundle_errors + errors
    print(f'{full_repo} {args.tag}: ' + ('PASS' if not errors else f'FAIL ({len(errors)})'))
    for line in notes:
        print(f'  note: {line}')
    for line in errors:
        print(f'  error: {line}')
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
