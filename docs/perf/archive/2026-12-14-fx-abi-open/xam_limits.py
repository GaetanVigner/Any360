"""Appends the xam_abi_bench rows to this folder's LIMITS.md (after tools/abi_limits.py wrote the sys_abi_bench ones):
the medians of xam_abi_bench_run1-3.txt against each row's bound from the latest earlier LIMITS.md that has it.

A bound on the ABI floor takes this run's floor (the "(ABI floor)" row's median). The handle-lookup rows of
2026-12-10-xam-abi were bounded by the floor plus the handle table's lock; the table is read without a lock now, so
their bound is the floor. Every other bound (a clock read, a lock, a host socket call) was measured bare in its
archive and is kept with its basis and Differs.

Rows without an original ("-") have no measure in the perf index and are left out.

  python -I docs/perf/archive/2026-12-14-fx-abi-open/xam_limits.py
"""
import re
import statistics
from pathlib import Path

HERE = Path(__file__).resolve().parent
ARCHIVE = HERE.parent
ROW = re.compile(r'^  (\S.*?)\s+\|\s+(\S+) \|\s+([0-9.]+)\s+[0-9.]+\s+[0-9.]+ \|')
FLOOR = re.compile(r'against the \(ABI floor\), ([0-9.]+) ns')
LOOKUP_LOCK = 'handle lookup lock'


def medians():
    times, floors = {}, []
    for path in sorted(HERE.glob('xam_abi_bench_run*.txt')):
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            f = FLOOR.search(line)
            if f:
                floors.append(float(f.group(1)))
            m = ROW.match(line)
            if m and m.group(2) != '-':
                times.setdefault(m.group(1).strip(), []).append(float(m.group(3)))
    return {name: statistics.median(values) for name, values in times.items()}, statistics.median(floors)


def earlier_limits():
    rows = {}
    for folder in sorted(p for p in ARCHIVE.iterdir() if p.is_dir() and p != HERE):
        path = folder / 'LIMITS.md'
        if not path.exists():
            continue
        columns = None
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            if not line.startswith('|'):
                columns = None
                continue
            cells = [c.strip() for c in line.strip('|').split('|')]
            if cells[0] == 'Function':
                columns = cells
                continue
            if columns is None or set(cells[0]) <= set('-: '):
                continue
            row = dict(zip(columns, cells))
            if row.get('Measure') == 'through the ABI' and 'Bound (ns)' in row:
                rows[row['Function']] = (float(row['Bound (ns)']), row.get('Basis', ''), row.get('Differs', ''),
                                         folder.name)
    return rows


def main():
    times, floor = medians()
    earlier = earlier_limits()
    lines = ['', '## xam_abi_bench rows', '',
             f'Medians of xam_abi_bench_run1-3.txt (`xam_abi_bench 9 - 0xF00`, cores 0x0F00, under the machine lock); '
             f'ABI floor {floor:.2f} ns, the median of each run\'s floor (the fastest call through its loop). Bounds from the latest earlier LIMITS.md '
             f'that has the row (named in the basis); those on the floor take this run\'s floor.', '',
             '| Function | Measure | Any360 (ns) | Bound (ns) | Basis | Differs |', '|---|---|---:|---:|---|---|']
    for name in sorted(times):
        if name not in earlier or name.startswith('('):
            continue
        bound, basis, differs, folder = earlier[name]
        if basis.startswith('ABI floor') or basis.startswith('floor + handle lookup'):
            if LOOKUP_LOCK in basis:
                basis = 'ABI floor (the handle table is read without a lock)'
            bound, basis = floor, basis if basis != 'ABI floor' else 'ABI floor'
        else:
            basis = f'{basis} ({folder})'
        lines.append(f'| {name} | through the ABI | {times[name]:.2f} | {bound:.2f} | {basis} | {differs} |')
    path = HERE / 'LIMITS.md'
    path.write_text(path.read_text(encoding='utf-8').rstrip('\n') + '\n' + '\n'.join(lines) + '\n', encoding='utf-8')
    print(f'xam_limits: {len(lines) - 8} rows appended, floor {floor:.2f} ns')


if __name__ == '__main__':
    main()
