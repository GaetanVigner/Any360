#!/usr/bin/env python3
"""Writes a title repository's README from the one template every title shares.

    python tools/title_readme.py <title> [--out <repo>/README.md]

Every title repository gets the same page, in the same order (docs: the game README and release spec):
title, pitch, badges, screenshots, how to play, the benchmark table, where the rewrite stands (the block
tools/title_progress.py refreshes), what it is built on, how to run and build it, credits and licence. What differs
comes from titles/<title>/readme.json (texts, screenshots), titles/<title>/progress.json (name, GitHub repository,
the system and graphics bindings) and titles/<title>/bench.json (the benchmark, one column per Any360 version,
oldest first: a new version adds a column, earlier columns are never rewritten). What is common is written here
once.

The README stays the repository's own: the tool writes only its managed sections, each between
<!-- title_readme:<section> begin <hash> --> and <!-- title_readme:<section> end -->, and keeps every other line as
it is, the progress block (<!-- progress:begin/end -->, refreshed by tools/title_progress.py --readme) included. A
line added by hand goes outside the markers, or into readme.json when the template should render it. A managed
section edited by hand (its hash no longer matches) stops the tool: move the edit, or pass --force. A README written
before the markers is rewritten whole, its progress block kept; if that would drop a line, the tool lists it and
stops (move it to readme.json, or pass --adopt). --diff prints the change and writes nothing.

    git -C <repo> pull; python -I tools/title_readme.py <title> --diff; python -I tools/title_readme.py <title>

bench.json:
    {"machine": "...", "route": "...",
     "columns": [{"any360": "0.1.726 (0cedb02)", "date": "2026-12-12", "resolution": "2560x1440 (2x)",
                  "launches": 6, "fps": 61.2, "median_fps": 60.8, "p10": 55.0, "p1": 48.3,
                  "cpu_pct": 245, "gpu_pct": 62, "memory_gb": 3.1, "raw": "docs/perf/<dir>/README.md", "note": ""}]}
Any figure may be missing (shown as a dash).

No game artwork in a README: readme.json "icon" is refused, and the "icon" section earlier versions wrote (the XEX
title image, docs/icon.png) is removed from the README (RETIRED). The game's icon is read from the player's own disc
(docs/TITLE_BUNDLE.md); tools/official_assets.py keeps extracted images out of every repository, and runs on the port's checkout once its
README is written (exit 1 and the refusals when it keeps an image its allowlist does not name). The licence is a
"License: ..." line of "legal" (docs/RELEASE.md).

readme.json "release": {"any360": "0.1.824 (781573ef)"}, the Any360 version the title's latest release was built on:
the Any360 badge shows it (the bench columns keep their own versions). Without it the badge falls back to the newest
bench column's version. readme.json "platforms" (default ["Windows"]) fills the platform badge; "playported", the
title's PlayPorted page, adds the "Listed on PlayPorted" badge.
"""
import argparse
import difflib
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path
from urllib.parse import quote

sys.path.insert(0, str(Path(__file__).resolve().parent))
import official_assets  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
ANY360 = 'https://github.com/GaetanVigner/Any360'
LAUNCHER = 'https://github.com/GaetanVigner/Any360Launcher'
TITLES = [('crackdown', 'Crackdown', 'GaetanVigner/CrackdownRewrite'),
          ('simpsons', 'The Simpsons Game', 'GaetanVigner/TheSimpsonsGameRewrite'),
          ('tdu', 'Test Drive Unlimited', 'GaetanVigner/TDURewrite'),
          ('codbo', 'Call of Duty: Black Ops', 'GaetanVigner/CoDBoRewrite'),
          ('mirrorsedge', "Mirror's Edge", 'GaetanVigner/MirrorsEdgeRewrite'),
          ('svr2009', 'WWE SmackDown vs. Raw 2009', 'GaetanVigner/SvR2009Rewrite'),
          ('splitsecond', 'Split/Second', 'GaetanVigner/SplitSecondRewrite'),
          ('farcry3', 'Far Cry 3', 'GaetanVigner/FarCry3Rewrite'),
          ('forza2', 'Forza Motorsport 2', 'GaetanVigner/Forza2Rewrite'),
          ('fable2', 'Fable II', 'GaetanVigner/Fable2Rewrite'),
          ('gta4', 'Grand Theft Auto IV', 'GaetanVigner/GTA4Rewrite'),
          ('burnoutparadise', 'Burnout Paradise', 'GaetanVigner/BurnoutParadiseRewrite')]
# The README's own markers: each managed section sits between '<!-- title_readme:<section> begin <hash> -->' and
# '<!-- title_readme:<section> end -->'. Everything outside them is never touched.
MARK = 'title_readme'
# Sections earlier versions wrote and this one removes from a README.
RETIRED = {'icon'}
BEGIN = re.compile(r'<!-- title_readme:([\w-]+) begin ([0-9a-f]{8}) -->')
PROGRESS_BEGIN, PROGRESS_END = '<!-- progress:begin -->', '<!-- progress:end -->'
# Rows of the benchmark table: (key, label, format). Higher is better for the frame rates.
BENCH_ROWS = [('fps', 'Average FPS', '{:.1f}'), ('median_fps', 'Median FPS', '{:.1f}'),
              ('p10', '10% low FPS', '{:.1f}'), ('p1', '1% low FPS', '{:.1f}'),
              ('cpu_pct', 'CPU (% of one core)', '{:.0f}%'), ('gpu_pct', 'GPU busy', '{:.0f}%'),
              ('memory_gb', 'Private memory', '{:.1f} GB'), ('resolution', 'Render resolution', '{}'),
              ('launches', 'Launches', '{}')]


def load(path, default=None):
    if default is not None and not path.exists():
        return default
    return json.loads(path.read_text(encoding='utf-8'))


def description(cfg):
    """The repository's one-line description (GitHub's About), the same sentence for every title."""
    return (f"{cfg['game']}, statically recompiled to native PC code and rewritten step by step onto Any360: "
            'no emulation left at the end. Progress and roadmap inside; no game data.')


def badge(label, message, colour):
    """A static shields.io badge's URL (dashes and underscores doubled, the rest URL-quoted)."""
    def esc(text):
        return quote(str(text).replace('-', '--').replace('_', '__'), safe='')
    return f'https://img.shields.io/badge/{esc(label)}-{esc(message)}-{colour}'


def short_version(any360):
    """'0.1.726 (0cedb02)' -> '0.1.726'."""
    return str(any360).split(' ')[0]


def release_any360(cfg, bench):
    """The Any360 version for the badge: the latest release's (readme.json "release"), else the newest bench
    column's; None when neither is known."""
    release = (cfg.get('release') or {}).get('any360')
    if release:
        return short_version(release)
    columns = bench.get('columns', [])
    return short_version(columns[-1]['any360']) if columns else None


def bench_table(bench):
    """The benchmark's Markdown table: one row a figure, one column an Any360 version, newest on the right."""
    columns = bench.get('columns', [])
    if not columns:
        return []
    head = '| | ' + ' | '.join(f"Any360 {short_version(c['any360'])} ({c.get('date', '')})".replace(' ()', '')
                                for c in columns) + ' |'
    rows = [head, '|---|' + '---:|' * len(columns)]
    for key, label, fmt in BENCH_ROWS:
        if not any(key in c for c in columns):
            continue
        cells = []
        for i, c in enumerate(columns):
            value = c.get(key)
            text = '–' if value is None else fmt.format(value)
            cells.append(f'**{text}**' if i == len(columns) - 1 and value is not None else text)
        rows.append(f'| {label} | ' + ' | '.join(cells) + ' |')
    rows.append('| Raw runs | ' + ' | '.join(f"[logs]({c['raw']})" if c.get('raw') else '–' for c in columns) + ' |')
    return rows


def sections(title, cfg, progress, bench):
    """The README as a list of (name, lines): a named section is managed (written between its markers, see merge());
    a None section is free text, written once in a new README and then the README's own (the progress block, which
    tools/title_progress.py fills)."""
    name = progress['name']
    repo = progress.get('github', '')
    out = []

    def section(key):
        out.append((key, []))

    def add(*lines):
        out[-1][1].extend(lines)

    section('header')
    add(f'# {name} (Xbox 360) — native PC recompilation (static recomp) on Any360', '')
    add(f"**{name} on PC, as native code.** This is an Xbox 360 recompilation: the game's PowerPC executable is "
        'statically recompiled (a recomp, not an emulator) into a native PC port, then moved step by step onto '
        f'[Any360]({ANY360}), native Xbox 360 system calls and a Vulkan renderer, for Windows desktops, Linux and the '
        'Steam Deck. Unlike an Xbox 360 decompilation, the original game code runs from the first day. '
        f"{cfg['pitch']}", '')

    section('badges')
    badges = []
    if repo:
        badges.append(f'[![Latest release](https://img.shields.io/github/v/release/{repo}?label=release)]'
                      f'(https://github.com/{repo}/releases/latest)')
    columns = bench.get('columns', [])
    any360 = release_any360(cfg, bench)
    if any360:
        badges.append(f"[![Any360]({badge('Any360', any360, 'blue')})]({ANY360})")
    platforms = cfg.get('platforms', ['Windows'])
    badges.append(f"![Platform]({badge('platform', ' | '.join(platforms), 'lightgrey')})")
    if cfg.get('playported'):  # readme.json "playported": the title's page on PlayPorted
        badges.append(f"[![Listed on PlayPorted](https://playported.com/badge.svg)]({cfg['playported']})")
    add(' '.join(badges), '')

    section('screenshots')
    screens = cfg.get('screens', [])
    if screens:  # a title just started may have none yet
        add('## Screenshots', '')
        width = {1: 720, 2: '49%', 3: '32%'}.get(len(screens), '24%')
        add('<p align="center">')
        for screen in screens:
            scene = screen.get('scene', screen.get('alt', ''))
            add(f'<img src="{screen["src"]}" width="{width}" '
                f'alt="{name} Xbox 360 recompiled PC screenshot – {scene}"/>')
        add('</p>', '', 'Drawn by Any360\'s Vulkan renderer from our own runs of the recompiled game.', '')

    section('play')
    add('## Play it', '')
    releases = f'https://github.com/{repo}/releases/latest' if repo else 'the releases page'
    add(f'1. Download the latest release: [{releases}]({releases}) (Windows x64; no game data in it).',
        '2. Dump your own copy of the game (see below) next to the executable, in `game\\`.',
        f'3. Launch it through [Any360Launcher]({LAUNCHER}), which finds your games, sets the options (resolution '
        'scale, frame rate, anti-aliasing, controls) and starts the port; or run the executable directly.', '',
        '**No game data and no game binaries are here.** ' + cfg['own_copy'], '')

    section('benchmark')
    add('## Benchmark', '')
    table = bench_table(bench)
    if table:
        add(f"Frame rate uncapped, the same route every launch ({bench.get('route', 'a fixed input replay')}); "
            f"{bench.get('machine', 'the maintainer’s PC')}. Each column is one Any360 version, newest on the right; "
            'older columns are kept as measured. The lows are the frame rates of the 90th and 99th percentile '
            'frame times: the stutter an average hides.', '', *table, '')
        notes = [f"- Any360 {short_version(c['any360'])}: {c['note']}" for c in columns if c.get('note')]
        if notes:
            add(*notes, '')
    else:
        add('Not measured yet.', '')

    section('progress')
    add('## Progress', '')
    section(None)
    add(PROGRESS_BEGIN, PROGRESS_END, '')
    section('stages')
    add("The game's PowerPC executable is translated ahead of time into C++ "
        '([ReXGlue](https://github.com/rexglue/rexglue-sdk)) and compiled for the PC, so the game\'s own code runs '
        'directly on the processor. Under it, something has to stand in for the console: its system calls, its GPU, '
        'the libraries the game was linked with. In a recompilation port that is an emulation layer. Here it is '
        'replaced piece by piece by native code, and the game\'s own functions are then rewritten in C++, each '
        'proven against the original, until the result is an ordinary portable program.', '',
        '| Step | What runs under the game | State here |', '|---|---|---|',
        f"| Recompiled | ReXGlue's runtime: emulated kernel, emulated GPU | {cfg['state']['recompiled']} |",
        f"| System calls | `any360::sys`, native implementations of the Xbox 360 system calls | {progress['sys']['where']} |",
        f"| Graphics | `any360::gfx`, a Vulkan renderer fed by the game's own draw commands | {progress['gfx']['where']} |",
        f"| Library functions | `any360::xdk`, host versions of the XDK functions linked into the game | {cfg['state']['library']} |",
        f"| Game code | C++ rewritten function by function, checked against the recompiled original | {cfg['state']['game']} |",
        '', 'Every system call, module and function, and what is missing in order: '
        '[docs/progress/PROGRESS.md](docs/progress/PROGRESS.md), [docs/progress/ROADMAP.md](docs/progress/ROADMAP.md).', '')

    section('built-on')
    add('## Built on', '',
        f'- **[Any360]({ANY360})**, the runtime: a system layer, a Vulkan renderer and a library of native functions '
        'written once for every Xbox 360 game, with the tools that measure how much of a game runs on them. A game is '
        'a test bench for it, not its target: what one game needed is there for the next.',
        '  - **`any360::sys`**: the console\'s system calls (files, threads, memory, profile and saves, audio with a '
        'native XMA decoder, input), each tested against the reference runtime.',
        '  - **`any360::gfx`**: the Xbox 360 GPU\'s command stream drawn by a Vulkan renderer (resolution scale, host '
        'anti-aliasing, frame rates above the console\'s).',
        '  - **`any360::xdk`**: the functions games link from the XDK, each with a reference model, unit tests and a '
        'benchmark, compared with the game\'s own code in game before it is bound.',
        f'- **[Any360Launcher]({LAUNCHER})**, the launcher: one place to find, configure and start every Any360 game.', '',
        'The other Xbox 360 games recompiled on Any360, each with the same report:', '')
    for key, title_name, title_repo in TITLES:
        here = ' (this repository)' if key == title else ''
        add(f'- [{title_name}](https://github.com/{title_repo}){here}')
    add('', f'How Any360 is designed and how far it is: [the project page]({ANY360}), '
        f'[its progress]({ANY360}/blob/main/docs/progress.svg), '
        f'[the rule native functions follow]({ANY360}/blob/main/docs/NATIVE_FUNCTIONS.md).', '')

    section('running')
    add('## Running it', '', *cfg['run'], '')
    add("`--any360_fps_overlay=true` draws Any360's frame counter over the top-left corner of the picture (frames per "
        'second, frame time and the slowest of the last half second, median and 10% / 1% lows of the last 512 frames, '
        'GPU time a frame): the same for every game on `any360::gfx`, off by default and free when off. The '
        "Any360Launcher's Video options switch it on. In game, Any360's keys: F2 shows or hides it, F5 saves a screenshot, "
        'F6 profiles every thread, F8 records a GPU capture (docs/GFX.md in Any360).', '')
    section('building')
    add('## Building it yourself', '', *cfg['build'], '')
    section('fork')
    if cfg.get('fork'):
        add('## This fork', '', *cfg['fork'], '')
    section('credits')
    add('## Credits', '', *[f'- {line}' for line in cfg['credits']],
        f'- [Any360]({ANY360}) for the system layer, the renderer and the native library functions.', '')
    section('legal')
    add('## Legal and licence', '', *cfg['legal'], '',
        'No game data, no game binaries and no keys are in this repository or its releases: you need your own copy '
        'of the game.', '',
        'AI tools (Claude Code) are used for code analysis, development, testing and documentation of this rewrite; '
        'changes are directed and tested by the maintainer.', '')
    return out


def digest(lines):
    """The short hash a begin marker carries: of the section's lines as written."""
    return hashlib.sha1('\n'.join(lines).encode('utf-8')).hexdigest()[:8]


def block(key, lines):
    """A managed section with its markers."""
    return [f'<!-- {MARK}:{key} begin {digest(lines)} -->', *lines, f'<!-- {MARK}:{key} end -->']


def render(title, cfg, progress, bench):
    """A new README's lines."""
    out = []
    for key, lines in sections(title, cfg, progress, bench):
        out.extend(lines if key is None else block(key, lines))
    return out


class Refused(Exception):
    """Writing would lose lines someone wrote by hand; the message lists them."""


def parse(lines):
    """A README's lines as segments: (None, lines) for free text, (key, lines, hash, edited) for a managed section."""
    segments, i = [], 0
    while i < len(lines):
        m = BEGIN.fullmatch(lines[i])
        if not m:
            if segments and segments[-1][0] is None:
                segments[-1][1].append(lines[i])
            else:
                segments.append((None, [lines[i]]))
            i += 1
            continue
        key, sha = m.group(1), m.group(2)
        end = f'<!-- {MARK}:{key} end -->'
        try:
            j = lines.index(end, i + 1)
        except ValueError:
            raise Refused(f'{key}: begin marker without "{end}"')
        body = lines[i + 1:j]
        segments.append((key, body, sha, digest(body) != sha))
        i = j + 1
    return segments


def progress_block(lines):
    """The lines between the progress markers, None when the README has none."""
    if PROGRESS_BEGIN in lines and PROGRESS_END in lines:
        a, b = lines.index(PROGRESS_BEGIN), lines.index(PROGRESS_END)
        if a < b:
            return lines[a + 1:b]
    return None


def merge(existing, fresh, adopt=False, force=False):
    """The README to write: fresh's managed sections, everything else kept from existing verbatim.

    existing: the README's current lines (None: no README yet); fresh: sections(). A section someone edited by hand
    (its hash no longer matches) raises Refused unless force. A README without markers (written before them) is
    rewritten whole, its progress block kept; if that would drop a line the fresh README lacks, Refused unless adopt
    (move the line to readme.json first)."""
    if existing is None:
        return [line for key, lines in fresh for line in (lines if key is None else block(key, lines))]
    managed = {key: lines for key, lines in fresh if key is not None}
    segments = parse(existing)
    if not any(seg[0] is not None for seg in segments):  # no markers yet: the whole README is the generator's
        out = [line for key, lines in fresh for line in (lines if key is None else block(key, lines))]
        kept = progress_block(existing)
        if kept is not None and progress_block(out) is not None:
            a = out.index(PROGRESS_BEGIN)
            out[a + 1:out.index(PROGRESS_END)] = kept
        lost = [line for line in existing if line.strip() and line not in out]
        if lost and not adopt:
            raise Refused('the README has no managed-section markers yet and these lines are not in the new one '
                          '(move them to readme.json, or pass --adopt to drop them):\n' +
                          '\n'.join(f'  - {line}' for line in lost))
        return out
    edited = [seg for seg in segments if seg[0] is not None and seg[0] not in RETIRED and seg[3]]
    if edited and not force:
        raise Refused('hand edits inside managed sections (move them to readme.json or outside the markers, or '
                      'pass --force to overwrite them):\n' + '\n'.join(
                          f'  [{seg[0]}] {line}' for seg in edited
                          for line in seg[1] if line not in managed.get(seg[0], [])))
    out, seen = [], set()
    order = [key for key, _ in fresh if key is not None]
    for seg in segments:
        key = seg[0]
        if key is None:
            out.extend(seg[1])
            continue
        if key in RETIRED:
            continue
        if key not in managed:  # a section this generator no longer writes: kept as it is
            out.extend([f'<!-- {MARK}:{key} begin {seg[2]} -->', *seg[1], f'<!-- {MARK}:{key} end -->'])
            continue
        # sections new to this generator come right before the next one the README has
        for new in order[:order.index(key)]:
            if new not in seen and new not in {s[0] for s in segments}:
                out.extend(block(new, managed[new]))
                seen.add(new)
        out.extend(block(key, managed[key]))
        seen.add(key)
    for new in order:
        if new not in seen:
            out.extend(block(new, managed[new]))
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('title')
    parser.add_argument('--out', type=Path, help='the README to write (default: "readme" of readme.json)')
    parser.add_argument('--description', action='store_true', help='print the repository description and stop')
    parser.add_argument('--diff', action='store_true', help='print what would change and write nothing')
    parser.add_argument('--adopt', action='store_true',
                        help='a README without markers yet: write it even if lines the new one lacks are dropped')
    parser.add_argument('--force', action='store_true', help='overwrite hand edits inside managed sections')
    args = parser.parse_args()
    folder = ROOT / 'titles' / args.title
    cfg = load(folder / 'readme.json')
    if 'icon' in cfg:
        print(f'title_readme: titles/{args.title}/readme.json has "icon": no game artwork in a README (the icon comes '
              "from the player's disc, docs/TITLE_BUNDLE.md); remove the key", file=sys.stderr)
        return 2
    if args.description:
        print(description(cfg))
        return 0
    progress = load(folder / 'progress.json')
    bench = load(folder / 'bench.json', {})
    target = args.out or Path(cfg['readme'])
    raw = target.read_bytes().decode('utf-8') if target.exists() else None
    crlf = raw is not None and '\r\n' in raw
    existing = raw.replace('\r\n', '\n').split('\n') if raw is not None else None
    try:
        out = merge(existing, sections(args.title, cfg, progress, bench), adopt=args.adopt, force=args.force)
    except Refused as error:
        print(f"{progress['name']}: {target} not written: {error}", file=sys.stderr)
        return 1
    if args.diff:
        sys.stdout.writelines(line + '\n' for line in difflib.unified_diff(
            existing or [], out, str(target), 'new', lineterm=''))
        return 0
    text = '\n'.join(out)
    target.write_bytes((text.replace('\n', '\r\n') if crlf else text).encode('utf-8'))
    print(f"{progress['name']}: wrote {target} ({len(out)} lines, {len(bench.get('columns', []))} bench column(s))")
    return port_artwork(target)


def port_artwork(readme: Path) -> int:
    """official_assets on the checkout the README sits in: 1 and the refusals when it keeps game artwork."""
    top = subprocess.run(['git', '-C', str(readme.resolve().parent), 'rev-parse', '--show-toplevel'],
                         capture_output=True, text=True)
    if top.returncode != 0:
        return 0
    repo = Path(top.stdout.strip())
    errors = official_assets.check(repo)
    for error in errors:
        print(f'{repo.name}: {error}', file=sys.stderr)
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
