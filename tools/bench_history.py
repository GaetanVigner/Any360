#!/usr/bin/env python3
"""any360_bench's performance across Any360's commits (docs/BENCH.md): every milestone commit built once, then run
round-robin under the same conditions, so the points on one chart are comparable (numbers from different A/B
archives are not: each was measured on a machine in its own state).

  python -I tools/bench_history.py build [--commits FILE]
      Builds bench/any360_bench.exe at each commit of FILE (default docs/perf/bench-history/commits.txt) in its own
      worktree (F:/Any360/any360-bench-history, detached) and build folder, on cores 8-13, and keeps each
      executable with its DLLs in out/history/<sha>/.
  python -I tools/bench_history.py run [--commits FILE] [--runs 5] [--frames 3000] [--scene city]
                                       [--lane a|small] [--label TEXT]
      Runs every built commit --runs times, round-robin (commit 1, 2, ..., n, then again), with --json, and appends
      one line a run to docs/perf/bench-history/results.jsonl. Lane a: cores 0-7 + the NVIDIA GPU; lane small:
      processors 12 and 14 (0x5000, two cores of the Radeon's lane) + the Radeon. Take the lane's lock first (the machine rules) and run only when no build runs.
  python -I tools/bench_history.py chart
      Writes docs/perf/bench-history/<scene>-<lane>.svg and docs/perf/bench-history/README.md from results.jsonl:
      per commit the median over its runs of FPS, the 1% low and the median frame time, with every run as a dot.
      A chart holds the runs of one processor mask: those of another go in <scene>-<lane>-<mask>.svg.

Each result has the mask it ran on. Results written before it was recorded ran on their lane's mask of then
(MASKS_BEFORE: the small lane was 0x3). Results on different masks are never put together.

commits.txt: one commit a line, "<sha> <label>" (# starts a comment), oldest first.
"""
import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HISTORY = ROOT / 'docs' / 'perf' / 'bench-history'
RESULTS = HISTORY / 'results.jsonl'
WORKTREE = Path('F:/Any360/any360-bench-history')
BUILD_DIR = WORKTREE / 'out' / 'bench'
STORE = ROOT / 'out' / 'history'
LANES = {'a': ('0xFF', 'NVIDIA'), 'small': ('0x5000', 'Radeon')}
MASKS_BEFORE = {'a': '0xFF', 'small': '0x3'}
FIGURES = (('fps', 'FPS'), ('p1_fps', '1% low FPS'), ('median_ms', 'median frame ms'))


def git(*args, cwd=ROOT):
    return subprocess.run(['git', *args], cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


def read_commits(path):
    commits = []
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        line = line.split('#', 1)[0].strip()
        if line:
            sha, _, label = line.partition(' ')
            commits.append((git('rev-parse', '--short=7', sha), label.strip() or sha))
    return commits


def build(args):
    if not WORKTREE.exists():
        git('worktree', 'add', '--detach', str(WORKTREE), 'origin/main')
    git('fetch', '-q', 'origin', cwd=WORKTREE)
    for sha, label in read_commits(args.commits):
        target = STORE / sha
        if (target / 'any360_bench.exe').exists():
            print(f'{sha} {label}: already built')
            continue
        git('checkout', '-q', '--detach', sha, cwd=WORKTREE)
        command = (f'start "" /affinity 3F00 /wait /b powershell -NoProfile -File "{WORKTREE / "bench" / "build.ps1"}" '
                   f'-BuildDir "{BUILD_DIR}"')
        result = subprocess.run(f'cmd /c {command}', capture_output=True, text=True)
        exe_dir = BUILD_DIR / 'bench'
        if result.returncode or not (exe_dir / 'any360_bench.exe').exists():
            print(f'{sha} {label}: build failed\n{result.stdout[-2000:]}{result.stderr[-2000:]}')
            continue
        target.mkdir(parents=True, exist_ok=True)
        for f in exe_dir.iterdir():
            if f.suffix.lower() in ('.exe', '.dll'):
                shutil.copy2(f, target / f.name)
        print(f'{sha} {label}: built')


def mask_of(record):
    return f"0x{int(record.get('mask') or MASKS_BEFORE[record['lane']], 16):X}"


def same_conditions(rows):
    """`rows`, refused when they ran on different processors."""
    masks = sorted({mask_of(r) for r in rows})
    if len(masks) > 1:
        raise ValueError(f'results on different processor masks are not comparable: {", ".join(masks)}')
    return rows


def chart_name(scene, lane, mask):
    return f'{scene}-{lane}' + ('' if mask == MASKS_BEFORE[lane] else f'-{mask}')


def supports(exe, option):
    return option.encode() in exe.read_bytes()


def run(args):
    mask, gpu = LANES[args.lane]
    commits = [(sha, label) for sha, label in read_commits(args.commits) if (STORE / sha / 'any360_bench.exe').exists()]
    if not commits:
        sys.exit('no built commit: run "build" first')
    HISTORY.mkdir(parents=True, exist_ok=True)
    for r in range(args.runs):
        for sha, label in commits:
            exe = STORE / sha / 'any360_bench.exe'
            out = STORE / sha / f'run-{args.scene}-{args.lane}-{datetime.now():%Y%m%d-%H%M%S}.json'
            options = [str(exe), '--frames', str(args.frames), '--json', str(out)]
            if supports(exe, '--timeout'):
                options += ['--timeout', str(args.timeout)]
            if args.scene != 'city':
                options += ['--scene', args.scene]
            if args.bench != 'v1':
                if not supports(exe, '--bench'):
                    print(f'run {r + 1} {sha}: skipped (no bench {args.bench} in this build)')
                    continue
                options += ['--bench', args.bench]
            if supports(exe, '--any360_cpu_affinity='):
                options += [f'--any360_cpu_affinity={mask}', f'--any360_gpu_device={gpu}']
            else:
                options += ['--gpu', gpu]
            command = f'start "" /affinity {mask[2:]} /wait /b ' + ' '.join(f'"{o}"' for o in options)
            bench = subprocess.Popen(f'cmd /c {command}', stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=STORE / sha)
            try:
                bench.wait(timeout=args.timeout + 60)
            except subprocess.TimeoutExpired:
                subprocess.run(['taskkill', '/f', '/t', '/pid', str(bench.pid)], capture_output=True)
                bench.wait()
                print(f'run {r + 1} {sha}: failed (hung past {args.timeout + 60:.0f} s)')
                continue
            if bench.returncode or not out.exists():
                print(f'run {r + 1} {sha}: failed ({bench.returncode})')
                continue
            data = json.loads(out.read_text(encoding='utf-8'))
            ran_on = data.get('mask', mask)
            if int(ran_on, 16) != int(mask, 16):
                print(f'run {r + 1} {sha}: failed (ran on {ran_on}, not {mask})')
                continue
            # The bench version and the Any360 version the run reports (builds before versions: v1, unknown).
            record = {'bench': data.get('bench', 'v1'), 'any360': data.get('any360', ''),
                      'sha': sha, 'label': label, 'scene': args.scene, 'lane': args.lane, 'mask': mask, 'run': r + 1,
                      'frames': args.frames, 'when': datetime.now().isoformat(timespec='seconds'),
                      'session': args.label, **{k: data.get(k) for k in
                                                ('fps', 'median_ms', 'p10_fps', 'p1_fps', 'slowest_ms', 'cpu_pct',
                                                 'gpu_pct', 'private_mb', 'device')}}
            with RESULTS.open('a', encoding='utf-8') as f:
                f.write(json.dumps(record) + '\n')
            print(f'run {r + 1} {sha} {label}: {record["fps"]:.1f} FPS, 1% low {record["p1_fps"]:.1f}')


def svg_chart(title, labels, series):
    """A chart a figure per row: each commit's median as a line point, its runs as dots."""
    width, row, left, top = 760, 170, 64, 36
    height = top + row * len(series) + 90
    step = (width - left - 24) / max(1, len(labels) - 1)
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" font-family="Segoe UI, sans-serif" '
           f'font-size="11"><rect width="100%" height="100%" fill="#fff"/>',
           f'<text x="{left}" y="20" font-size="14" font-weight="600">{title}</text>']
    for i, (name, runs) in enumerate(series):
        y0 = top + i * row
        values = [v for rs in runs for v in rs]
        if not values:
            continue
        lo, hi = min(values), max(values)
        pad = (hi - lo) * 0.1 or 1
        lo, hi = max(0, lo - pad), hi + pad
        y = lambda v: y0 + row - 30 - (v - lo) / (hi - lo) * (row - 50)
        out.append(f'<text x="8" y="{y0 + 14}" font-weight="600">{name}</text>')
        for t in (lo, (lo + hi) / 2, hi):
            out.append(f'<line x1="{left}" x2="{width - 16}" y1="{y(t):.1f}" y2="{y(t):.1f}" stroke="#eee"/>'
                       f'<text x="{left - 6}" y="{y(t) + 4:.1f}" text-anchor="end" fill="#666">{t:.1f}</text>')
        points = []
        for j, rs in enumerate(runs):
            x = left + j * step
            for v in rs:
                out.append(f'<circle cx="{x:.1f}" cy="{y(v):.1f}" r="2.2" fill="#9ab"/>')
            if rs:
                points.append(f'{x:.1f},{y(statistics.median(rs)):.1f}')
        out.append(f'<polyline points="{" ".join(points)}" fill="none" stroke="#2563eb" stroke-width="2"/>')
    base = top + row * len(series)
    for j, label in enumerate(labels):
        x = left + j * step
        out.append(f'<text transform="translate({x:.1f},{base + 8}) rotate(35)" fill="#333">{label}</text>')
    out.append('</svg>')
    return '\n'.join(out)


def chart(args):
    if not RESULTS.exists():
        sys.exit('no results yet')
    records = [json.loads(line) for line in RESULTS.read_text(encoding='utf-8').splitlines() if line.strip()]
    order = [sha for sha, _ in read_commits(args.commits)]
    lines = ['# any360_bench across commits', '',
             'Generated by `tools/bench_history.py chart` from `results.jsonl`: each milestone commit built once and run '
             'round-robin under the same conditions (docs/BENCH.md). Medians over each commit\'s runs; the charts show '
             'every run as a dot.', '']
    if (HISTORY / 'conditions.md').exists():
        lines += (HISTORY / 'conditions.md').read_text(encoding='utf-8').strip().splitlines() + ['']
    for scene, lane, mask in sorted({(r['scene'], r['lane'], mask_of(r)) for r in records}):
        rows = same_conditions([r for r in records if (r['scene'], r['lane'], mask_of(r)) == (scene, lane, mask)])
        shas = [s for s in order if any(r['sha'] == s for r in rows)]
        labels = [f'{s} {next(r["label"] for r in rows if r["sha"] == s)}' for s in shas]
        series = [(name, [[r[key] for r in rows if r['sha'] == s and r.get(key) is not None] for s in shas])
                  for key, name in FIGURES]
        name = chart_name(scene, lane, mask)
        (HISTORY / f'{name}.svg').write_text(svg_chart(f'{scene}, lane {lane}, processors {mask}', labels, series), encoding='utf-8')
        lines += [f'## {scene}, lane {lane}, processors {mask}', '', f'![{name}]({name}.svg)', '',
                  '| commit | runs | FPS | 1% low | 10% low | median ms | CPU % | private MB |', '|---|---|---|---|---|---|---|---|']
        for s, label in zip(shas, labels):
            rs = [r for r in rows if r['sha'] == s]
            med = lambda k: statistics.median([r[k] for r in rs if r.get(k) is not None] or [0])
            lines.append(f'| {label} | {len(rs)} | {med("fps"):.1f} | {med("p1_fps"):.1f} | {med("p10_fps"):.1f} | '
                         f'{med("median_ms"):.2f} | {med("cpu_pct"):.0f} | {med("private_mb"):.0f} |')
        lines.append('')
    (HISTORY / 'README.md').write_text('\n'.join(lines), encoding='utf-8')
    print(f'wrote {HISTORY / "README.md"}')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    for name in ('build', 'run', 'chart'):
        p = sub.add_parser(name)
        p.add_argument('--commits', default=str(HISTORY / 'commits.txt'))
        if name == 'run':
            p.add_argument('--runs', type=int, default=5)
            p.add_argument('--frames', type=int, default=3000)
            p.add_argument('--scene', default='city')
            p.add_argument('--bench', choices=('v1', 'v2'), default='v1')
            p.add_argument('--lane', choices=LANES, default='a')
            p.add_argument('--timeout', type=float, default=300)
            p.add_argument('--label', default='')
    args = parser.parse_args()
    {'build': build, 'run': run, 'chart': chart}[args.command](args)


if __name__ == '__main__':
    main()
