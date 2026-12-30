#!/usr/bin/env python3
"""Keeps a game's official artwork out of a repository: what is read from a disc stays on the player's machine.

    python -I tools/official_assets.py                    Any360 itself (its tracked files)
    python -I tools/official_assets.py --repo <checkout>  another repository (a title port, the launcher, the catalog)
    python -I tools/official_assets.py --tree <rev>       the files of a commit instead of the tracked ones

Refused, each with the file and why:
- an image file (png, jpg, gif, bmp, ico, icns, webp, tga, dds, xpm) that the repository's allowlist does not name:
  tools/images_allowed.txt in Any360, .images_allowed.txt at the top of any other repository. One line a pattern,
  `<glob><TAB or two spaces><origin>` (fnmatch, '*' crosses folders; '#' starts a comment): every image says where it
  comes from (drawn by us, rendered by the port, a third-party library's own file...). Never a file extracted from a
  disc or an executable (the title image, achievement icons, dashboard tiles);
- an image of any name, listed or not, byte-equal to one in the local title bundles (<ANY360_HOME>/titles/*:
  icons/title.png, icons/achievements/*, art/*, what the launcher and tools/title_metadata.py extract from the disc),
  except under a pattern whose origin starts with "public box art" (the catalog's covers);
- a text file holding a base64 raster image (a data: URI of a PNG, JPEG... in base64) that the allowlist does not name;
- a titles/<id>/readme.json with an "icon" key.

Exit 0: clean; 1: refused (one line a file). tools/push.py runs it on the commit it pushes; ctest
tools_official_assets_tests runs tools/test_official_assets.py and this check on Any360's tracked files.
"""
from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
IMAGE = re.compile(r'\.(png|jpe?g|gif|bmp|ico|icns|webp|tga|dds|xpm)$', re.IGNORECASE)
BASE64_RASTER = re.compile(rb'data:image/(png|jpe?g|gif|bmp|webp|x-icon|vnd\.microsoft\.icon);base64,', re.IGNORECASE)
TEXT = re.compile(r'\.(md|html?|svg|json|js|ts|vue|css|py|txt|xml|toml|yml|yaml|cs|cpp|h|rs)$', re.IGNORECASE)
BOX_ART = 'public box art'
MAX_TEXT = 4 * 1024 * 1024


def allowlist_path(repo: Path) -> Path:
    own = repo / 'tools' / 'images_allowed.txt'
    return own if (repo / 'tools' / 'official_assets.py').exists() else repo / '.images_allowed.txt'


def read_allowlist(path: Path) -> list[tuple[str, str]]:
    """[(glob, origin)]; a line without an origin is an error."""
    rules = []
    if not path.exists():
        return rules
    for n, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        parts = re.split(r'\t+| {2,}', line.strip(), maxsplit=1)
        if len(parts) != 2 or not parts[1].strip():
            raise ValueError(f'{path.name}:{n}: "{line.strip()}" has no origin (<glob><TAB><origin>)')
        rules.append((parts[0], parts[1].strip()))
    return rules


def rule_for(path: str, rules: list[tuple[str, str]]) -> tuple[str, str] | None:
    for glob, origin in rules:
        if fnmatch.fnmatchcase(path, glob):
            return glob, origin
    return None


def blob_sha(data: bytes) -> str:
    return hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest()


def bundles_root() -> Path:
    home = os.environ.get('ANY360_HOME')
    if home:
        return Path(home)
    if sys.platform == 'win32' and os.environ.get('LOCALAPPDATA'):
        return Path(os.environ['LOCALAPPDATA']) / 'Any360'
    return Path(os.environ.get('XDG_DATA_HOME') or Path.home() / '.local' / 'share') / 'Any360'


def bundle_images(root: Path | None = None) -> dict[str, str]:
    """{git blob sha: path} of every image in the local title bundles."""
    titles = (root or bundles_root()) / 'titles'
    out = {}
    if titles.is_dir():
        for path in titles.rglob('*'):
            if path.is_file() and IMAGE.search(path.name):
                out[blob_sha(path.read_bytes())] = str(path.relative_to(titles)).replace('\\', '/')
    return out


def git(repo: Path, *args: str) -> bytes:
    return subprocess.run(['git', '-C', str(repo), *args], capture_output=True, check=True).stdout


def files(repo: Path, tree: str | None) -> list[tuple[str, str | None]]:
    """[(path, blob sha)] of a commit's tree; without one, [(path, None)] of the files git tracks or would add
    (tracked and untracked, not ignored), read from the working tree."""
    out = []
    if tree:
        for line in git(repo, 'ls-tree', '-r', '-z', tree).split(b'\0'):
            if line:
                meta, path = line.split(b'\t', 1)
                _, kind, sha = meta.split()
                if kind == b'blob':
                    out.append((path.decode(), sha.decode()))
        return out
    for path in sorted(set(git(repo, 'ls-files', '-co', '--exclude-standard', '-z').split(b'\0'))):
        if path and (repo / path.decode()).is_file():
            out.append((path.decode(), None))
    return out


def read_blobs(repo: Path, shas: list[str]) -> dict[str, bytes]:
    """{sha: content}, through one git cat-file --batch."""
    if not shas:
        return {}
    out = subprocess.run(['git', '-C', str(repo), 'cat-file', '--batch'], input=''.join(f'{s}\n' for s in shas).encode(),
                         capture_output=True, check=True).stdout
    blobs, at = {}, 0
    while at < len(out):
        end = out.index(b'\n', at)
        head = out[at:end].split()
        at = end + 1
        if len(head) < 3:
            continue
        size = int(head[2])
        blobs[head[0].decode()] = out[at:at + size]
        at += size + 1
    return blobs


def check(repo: Path, tree: str | None = None, known: dict[str, str] | None = None,
          allowlist: Path | None = None) -> list[str]:
    """The refusals, one line a file."""
    allowlist = allowlist or allowlist_path(repo)
    try:
        rules = read_allowlist(allowlist)
    except ValueError as e:
        return [str(e)]
    known = bundle_images() if known is None else known
    entries = files(repo, tree)
    blobs = read_blobs(repo, sorted({sha for path, sha in entries if sha and TEXT.search(path) and not IMAGE.search(path)}))

    def content(path: str, sha: str | None) -> bytes:
        if sha:
            return blobs.get(sha, b'')
        try:
            return (repo / path).read_bytes()
        except OSError:
            return b''

    errors = []
    for path, sha in entries:
        rule = rule_for(path, rules)
        if IMAGE.search(path):
            digest = sha or blob_sha(content(path, None))
            if digest in known and not (rule and rule[1].lower().startswith(BOX_ART)):
                errors.append(f'{path}: the same image as {known[digest]} in the title bundles: extracted from a disc')
            elif rule is None:
                errors.append(f'{path}: image not in {allowlist.name} (add "<glob><TAB><origin>"; '
                              'never artwork extracted from a disc or an executable)')
            continue
        if not TEXT.search(path):
            continue
        data = content(path, sha)
        if Path(path).name == 'readme.json' and path.startswith('titles/'):
            try:
                if 'icon' in json.loads(data.decode('utf-8-sig')):
                    errors.append(f'{path}: "icon" key: no game artwork in a README')
            except (ValueError, UnicodeDecodeError):
                pass
        if rule is None and len(data) <= MAX_TEXT and BASE64_RASTER.search(data):
            errors.append(f'{path}: holds a base64 raster image (data:image/...;base64): name it in '
                          f'{allowlist.name} with its origin, or remove it')
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--repo', type=Path, default=ROOT, help='the checkout to check (default: Any360)')
    parser.add_argument('--tree', help="a commit to check instead of the tracked files (push.py: the pushed one)")
    parser.add_argument('--allowlist', type=Path, help='the allowlist (default: the repository\'s own)')
    args = parser.parse_args(argv)
    errors = check(args.repo, args.tree, allowlist=args.allowlist)
    for error in errors:
        print(f'official_assets: {error}')
    if not errors:
        print(f'official_assets: {args.repo.resolve().name}: no extracted game artwork')
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
