import re
import statistics as s
import sys

LINE = re.compile(r'Any360: ([\d.]+) FPS with the diagnostics off.*?median [\d.]+ ms \(([\d.]+) FPS\), 10% low ([\d.]+) FPS, 1% low ([\d.]+) FPS')
STAMP = re.compile(r'^\[\d+-\d+-\d+ (\d+):(\d+):([\d.]+)\]')


def launch(path, after):
    t0, rows = None, []
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = STAMP.match(line)
            if not m:
                continue
            t = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))
            t0 = t if t0 is None else t0
            if t - t0 < after:
                continue
            m = LINE.search(line)
            if m:
                rows.append([float(x) for x in m.groups()])
    return [s.mean(c) for c in zip(*rows)]


def t_of(a, b):
    return (s.mean(b) - s.mean(a)) / ((s.variance(a) / len(a) + s.variance(b) / len(b)) ** 0.5)


after = float(sys.argv[1])
tags = sys.argv[2].split(',')
sides = {}
for side in ('base', 'compact'):
    sides[side] = [launch(f'ab_simpsons{tag}_{side}_run{i}.log', after) for tag in tags for i in range(1, 6)]
for k, name in enumerate(('mean FPS', 'median FPS', '10% low', '1% low')):
    a = [r[k] for r in sides['base']]
    b = [r[k] for r in sides['compact']]
    print(f'{name}: base {s.mean(a):.1f} (sd {s.stdev(a):.1f}), compact {s.mean(b):.1f} (sd {s.stdev(b):.1f}), per-launch t {t_of(a, b):+.2f} (compact - base)')
