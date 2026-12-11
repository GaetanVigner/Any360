import glob, re, statistics, sys
from collections import defaultdict

d = sys.argv[1]
case = re.compile(r'cpu_dispatch_bench: (\d+) distinct targets?, (target in a register|target read)')
row = re.compile(r'cpu_dispatch_bench:\s+(recompiled dispatch|compact table).*?\s+([\d.]+) ns')
ratios = defaultdict(list)
deltas = defaultdict(list)
for p in sorted(glob.glob(f'{d}/cpu_dispatch_bench_*_run*.txt')):
    if '_cold_' in p:
        continue
    cur = None
    vals = {}
    for line in open(p, encoding='utf-8-sig'):
        m = case.search(line)
        if m:
            cur = (int(m.group(1)), 'register' if 'register' in m.group(2) else 'vtable')
            vals = {}
            continue
        m = row.search(line)
        if m and cur:
            vals[m.group(1)] = float(m.group(2))
            if len(vals) == 2:
                r = vals['recompiled dispatch'] / vals['compact table']
                ratios[cur].append(r)
                deltas[cur].append(vals['recompiled dispatch'] - vals['compact table'])
for k in sorted(ratios):
    r = ratios[k]
    print(f'N={k[0]:>5} {k[1]:8}: 8B/4B median {statistics.median(r):.3f} (min {min(r):.3f}, max {max(r):.3f}, '
          f'{len(r)} runs), 8B-4B median {statistics.median(deltas[k]):+.3f} ns')
