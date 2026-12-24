#!/usr/bin/env python3
"""The lower bound of every system call sys_abi_bench times through the PowerPC ABI, written as the folder's LIMITS.md
(the perf index's limit table: Function, Measure, Any360 ns, Bound ns, Basis).

A row's bound is its ABI calls times the floor the same runs measured: the fastest call through the bench's loop, the
empty function's (the `floor:` line) or any row's, a call alone: no implementation of a call can take less than the
call itself. A row whose Any360 time is
within `--at` of that bound is at the call floor; above it, the call's own work sets its time.

  python -I tools/abi_limits.py docs/perf/archive/<date>-<step> [--at 1.25]
"""
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from perf_index import abi_rows  # noqa: E402

FLOOR = re.compile(r'^\s+floor: an empty function through the same loop ([0-9.]+) ns a call')
YIELD = re.compile(r'^\s+host: std::this_thread::yield alone ([0-9.]+) ns a call')
# The rows whose work includes an OS yield (a zero delay yields the host thread): bound = the call + the yield.
YIELDS = ('KeDelayExecutionThread (0)', 'KeDelayExecutionThread (0, alertable)')
# The rows whose Any360 side makes more than one ABI call (pairs, streams): name prefix -> calls.
CALLS = {
    'XamAllocEx (': 2,
    'LDICreateDecompression + Destroy': 2,
    'LDIDecompress (stream: 32 chunks': 34,
    'XamProfileOpen + XamProfileClose': 2,
}


def calls(name):
    return next((n for prefix, n in CALLS.items() if name.startswith(prefix)), 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('folder', type=Path)
    parser.add_argument('--at', type=float, default=1.25, help='Any360 / bound under which a row is at the call floor')
    args = parser.parse_args()
    runs = sorted(args.folder.glob('sys_abi_bench_run*.txt'))
    if not runs:
        raise SystemExit(f'abi_limits: no sys_abi_bench_run*.txt in {args.folder}')
    floors, yields, best = [], [], {}
    for path in runs:
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            m = FLOOR.match(line)
            if m:
                floors.append(float(m.group(1)))
            m = YIELD.match(line)
            if m:
                yields.append(float(m.group(1)))
        for key, row in abi_rows(path):
            if key not in best or row['ns'] < best[key]['ns']:
                best[key] = row
    if not floors:
        raise SystemExit('abi_limits: the runs print no floor line')
    floor = min(floors + [row['ns'] / calls(name) for (name, _), row in best.items()])
    lines = ['# Limits: system calls through the PowerPC ABI', '',
             f'Bound = the row\'s ABI calls x the call floor, {floor:.2f} ns (the fastest call through sys_abi_bench\'s '
             f'loop, the empty function or a row, over {len(runs)} runs). Ceiling = original / bound.', '',
             '| Function | Measure | Any360 (ns) | Bound (ns) | Basis |', '|---|---|---:|---:|---|']
    at_floor = under = 0
    below = []
    stub_file = Path(__file__).resolve().parent.parent / 'docs' / 'perf' / 'reference_stubs.txt'
    stubs = set(stub_file.read_text(encoding='utf-8').split()) if stub_file.exists() else set()
    for key in [key for key in best if key[0].split(' ')[0] in stubs]:
        best[key] = dict(best[key], versus_ns=None)
    without = sorted(name for (name, _), row in best.items() if not row['versus_ns'])
    for (name, measure), row in sorted(best.items(), key=lambda kv: kv[0][0].lower()):
        if name in YIELDS and yields:
            bound = floor + min(yields)
            if row['ns'] < bound:
                below.append(f'{name} {row["ns"]:.2f} < {bound:.2f}')
            lines.append(f'| {name} | {measure} | {row["ns"]:.1f} | {bound:.2f} | 1 ABI call x {floor:.2f} ns floor + the '
                         f'host thread\'s yield (std::this_thread::yield alone, {min(yields):.1f} ns, the OS\'s); no '
                         f'original |')
            without.remove(name)
            continue
        if not row['versus_ns']:
            continue
        n = calls(name)
        bound = n * floor
        ceiling = row['versus_ns'] / bound
        if row['ns'] < bound:
            below.append(f'{name} {row["ns"]:.2f} < {bound:.2f}')
        at = row['ns'] <= args.at * bound
        at_floor += at
        under += ceiling < 100
        what = 'at the call floor' if at else 'the call\'s own work above the floor'
        lines.append(f'| {name} | {measure} | {row["ns"]:.1f} | {bound:.2f} | {n} ABI call{"s" if n > 1 else ""} x '
                     f'{floor:.2f} ns floor; ceiling {ceiling:.0f}x; {what} |')
    if below:
        raise SystemExit(f'abi_limits: rows measured under their bound (the floor is too high): {below}')
    (args.folder / 'LIMITS.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(f'abi_limits: {len(best) - len(without)} rows ({len(without)} without an original left out: {without}), floor {floor:.2f} ns, ceiling under 100x: {under}, at the call floor '
          f'(<= {args.at}x bound): {at_floor}')


if __name__ == '__main__':
    main()
