#!/usr/bin/env python3
"""Writes a title repository's README from the one template every title shares.

    python tools/title_readme.py <title> [--out <repo>/README.md]

Every title repository gets the same page, in the same order (docs: the game README and release spec):
title, pitch, badges, screenshots, how to play, the benchmark table, where the rewrite stands (the block
tools/title_progress.py refreshes), what it is built on, how to run and build it, credits and licence. What differs
comes from titles/<title>/readme.json (texts, screenshots), titles/<title>/progress.json (name, GitHub repository,
the system and graphics bindings) and titles/<title>/bench.json (the benchmark, one column per Any360 version,
oldest first: a new version adds a column, earlier columns are never rewritten). What is common is written here
once. Run tools/title_progress.py afterwards: it fills the progress block.

bench.json:
    {"machine": "...", "route": "...",
     "columns": [{"any360": "0.1.726 (0cedb02)", "date": "2026-12-12", "resolution": "2560x1440 (2x)",
                  "launches": 6, "fps": 61.2, "median_fps": 60.8, "p10": 55.0, "p1": 48.3,
                  "cpu_pct": 245, "gpu_pct": 62, "memory_gb": 3.1, "raw": "docs/perf/<dir>/README.md", "note": ""}]}
Any figure may be missing (shown as a dash).

readme.json "release": {"any360": "0.1.824 (781573ef)"}, the Any360 version the title's latest release was built on:
the Any360 badge shows it (the bench columns keep their own versions). Without it the badge falls back to the newest
bench column's version.
"""
import argparse
import json
import sys
from pathlib import Path
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[1]
ANY360 = 'https://github.com/GaetanVigner/Any360'
LAUNCHER = 'https://github.com/GaetanVigner/Any360Launcher'
TITLES = [('crackdown', 'Crackdown', 'GaetanVigner/CrackdownRewrite'),
          ('simpsons', 'The Simpsons Game', 'GaetanVigner/TheSimpsonsGameRewrite'),
          ('tdu', 'Test Drive Unlimited', 'GaetanVigner/TDURewrite'),
          ('codbo', 'Call of Duty: Black Ops', 'GaetanVigner/CoDBoRewrite'),
          ('mirrorsedge', "Mirror's Edge", 'GaetanVigner/MirrorsEdgeRewrite'),
          ('svr2009', 'WWE SmackDown vs. Raw 2009', 'GaetanVigner/SvR2009Rewrite'),
          ('splitsecond', 'Split/Second', 'GaetanVigner/SplitSecondRewrite')]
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


def render(title, cfg, progress, bench):
    """The README's lines."""
    name = progress['name']
    repo = progress.get('github', '')
    out = []

    def add(*lines):
        out.extend(lines)

    add(f'# {name} (Xbox 360) — native PC recompilation (static recomp) on Any360', '')
    add(f"**{name} on PC, as native code.** This is an Xbox 360 recompilation: the game's PowerPC executable is "
        'statically recompiled (a recomp, not an emulator) into a native PC port, then moved step by step onto '
        f'[Any360]({ANY360}), native Xbox 360 system calls and a Vulkan renderer, for Windows desktops, Linux and the '
        'Steam Deck. Unlike an Xbox 360 decompilation, the original game code runs from the first day. '
        f"{cfg['pitch']}", '')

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
    add(' '.join(badges), '')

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

    add('## Play it', '')
    releases = f'https://github.com/{repo}/releases/latest' if repo else 'the releases page'
    add(f'1. Download the latest release: [{releases}]({releases}) (Windows x64; no game data in it).',
        '2. Dump your own copy of the game (see below) next to the executable, in `game\\`.',
        f'3. Launch it through [Any360Launcher]({LAUNCHER}), which finds your games, sets the options (resolution '
        'scale, frame rate, anti-aliasing, controls) and starts the port; or run the executable directly.', '',
        '**No game data and no game binaries are here.** ' + cfg['own_copy'], '')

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

    add('## Progress', '', '<!-- progress:begin -->', '<!-- progress:end -->', '')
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

    add('## Running it', '', *cfg['run'], '')
    add("`--any360_fps_overlay=true` draws Any360's frame counter over the top-left corner of the picture (frames per "
        'second, frame time and the slowest of the last half second, median and 10% / 1% lows of the last 512 frames, '
        'GPU time a frame): the same for every game on `any360::gfx`, off by default and free when off. The '
        "Any360Launcher's Video options switch it on. In game, Any360's keys: F2 shows or hides it, F5 saves a screenshot, "
        'F6 profiles every thread, F8 records a GPU capture (docs/GFX.md in Any360).', '')
    add('## Building it yourself', '', *cfg['build'], '')
    if cfg.get('fork'):
        add('## This fork', '', *cfg['fork'], '')
    add('## Credits', '', *[f'- {line}' for line in cfg['credits']],
        f'- [Any360]({ANY360}) for the system layer, the renderer and the native library functions.', '')
    add('## Legal and licence', '', *cfg['legal'], '',
        'No game data, no game binaries and no keys are in this repository or its releases: you need your own copy '
        'of the game.', '',
        'AI tools (Claude Code) are used for code analysis, development, testing and documentation of this rewrite; '
        'changes are directed and tested by the maintainer.', '')
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('title')
    parser.add_argument('--out', type=Path, help='the README to write (default: "readme" of readme.json)')
    parser.add_argument('--description', action='store_true', help='print the repository description and stop')
    args = parser.parse_args()
    folder = ROOT / 'titles' / args.title
    cfg = load(folder / 'readme.json')
    if args.description:
        print(description(cfg))
        return 0
    progress = load(folder / 'progress.json')
    bench = load(folder / 'bench.json', {})
    out = render(args.title, cfg, progress, bench)
    target = args.out or Path(cfg['readme'])
    target.write_bytes('\n'.join(out).encode('utf-8'))
    print(f"{progress['name']}: wrote {target} ({len(out)} lines, {len(bench.get('columns', []))} bench column(s))")
    return 0


if __name__ == '__main__':
    sys.exit(main())
