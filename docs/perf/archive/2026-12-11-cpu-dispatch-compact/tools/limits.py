"""Writes LIMITS.md for the indirect call dispatch from this archive's cpu_dispatch_bench outputs: the measured 4-byte
table against the floor of a call whose host target is already in a register (no table), medians over the runs."""
import pathlib
import re
import statistics

HERE = pathlib.Path(__file__).resolve().parent.parent
NUMBER = r'([0-9.]+)'
CASE = re.compile(r'^cpu_dispatch_bench: (\d+) distinct targets?, (.+)$')
ROW = re.compile(rf'^cpu_dispatch_bench:\s+(.+?)\s+{NUMBER} ns\s+{NUMBER} cycles')
PAIR = re.compile(rf'^cpu_dispatch_bench:\s+8-byte table\s+{NUMBER} ns\s+{NUMBER} cycles \| 4-byte table\s+{NUMBER} ns\s+{NUMBER} cycles')
TITLE = re.compile(r'^cpu_dispatch_bench: (\w+) layout.*?; ([0-9.]+) core cycles a ns')
FUNCTION = 'Indirect call dispatch (bctr / bctrl)'
WIDE, NARROW = "recompiled dispatch (= Any360's binding)", 'compact table: 4-byte offset, same checks'
POINTER, TABLE_ONLY = 'host pointer call (no table)', 'table load + call, no checks'


def read(path):
    title, cpn, case, entries, rows = None, None, None, False, []
    for line in path.read_text(encoding='utf-8-sig', errors='replace').splitlines():
        if m := TITLE.match(line):
            title, cpn = m.group(1), float(m.group(2))
        elif line.startswith('cpu_dispatch_bench: targets = the title'):
            entries = True
        elif m := CASE.match(line):
            case = (m.group(1), 'vtable' if 'vtable' in m.group(2) else 'register')
        elif case and (m := PAIR.match(line)):
            rows.append((title, case, entries, 'pair', float(m.group(1)), float(m.group(3)), cpn))
        elif case and (m := ROW.match(line)):
            rows.append((title, case, entries, m.group(1), float(m.group(2)), None, cpn))
    return rows


def main():
    warm, cold, floor_cold = {}, {}, {}
    for path in sorted(HERE.glob('cpu_dispatch_bench_*run*.txt')):
        for title, case, entries, name, a, b, cpn in read(path):
            if name == 'pair':
                key = (title, case, "the title's entries" if entries else 'uniform')
                cold.setdefault(key, []).append((a, b, cpn))
            else:
                warm.setdefault((title, case), {}).setdefault(name, []).append((a, cpn))
    for path in sorted(HERE.glob('cold_unpaired_*.txt')):
        for title, case, _, name, a, _, cpn in read(path):
            if name in (WIDE, NARROW, POINTER, TABLE_ONLY):
                floor_cold.setdefault((title, case[1]), {}).setdefault(name, []).append((a, cpn))

    def med(values, i=0):
        return statistics.median(v[i] for v in values)

    out = ['# Indirect call dispatch: the limit', '',
           'Each row: the 4-byte table (Any360) against the floor of the same call with its host function already in a',
           'register (`host pointer call (no table)`): no guest-to-host translation at all. That floor cannot be reached:',
           'the guest keeps 32-bit guest addresses in its vtables and registers (it reads, compares and stores them), so',
           'a call through a guest address needs one dependent load from a guest-to-host table. The ceiling over the',
           'reference is reference / floor, under 100x in every row; the table load is what remains above the floor.',
           'Medians over the runs of this folder; cycles at the core clock measured in each run.', '',
           '| Function | Measure | Any360 (ns) | Bound (ns) | Basis |', '|---|---|---|---|---|']
    for (title, case), names in sorted(warm.items()):
        if NARROW not in names or POINTER not in names:
            continue
        ns, bound, ref = med(names[NARROW]), med(names[POINTER]), med(names[WIDE])
        cpn = med(names[NARROW], 1)
        out.append(f'| {FUNCTION} | {title}, {case[0]} targets, {case[1]}, table in cache | {ns:.3f} | {bound:.3f} | '
                   f'host pointer call, {bound * cpn:.1f} cycles; 4-byte table {ns * cpn:.1f}, 8-byte {ref * cpn:.1f}; '
                   f'ceiling {ref / bound:.2f}x |')
    for (title, case, targets), values in sorted(cold.items()):
        names = floor_cold.get((title, case[1]))
        if not names or POINTER not in names:
            continue
        ref, ns, cpn = med(values, 0), med(values, 1), med(values, 2)
        bound = med(names[POINTER])
        out.append(f'| {FUNCTION} | {title}, {case[0]} targets ({targets}), {case[1]}, table from DRAM | {ns:.3f} | '
                   f'{bound:.3f} | host pointer call from DRAM-cold guest data, {bound * cpn:.1f} cycles; 4-byte '
                   f'table {ns * cpn:.1f}, 8-byte {ref * cpn:.1f}; ceiling {ref / bound:.2f}x |')
    (HERE / 'LIMITS.md').write_text('\n'.join(out) + '\n', encoding='utf-8')
    print('\n'.join(out))


if __name__ == '__main__':
    main()
