import re
import statistics
import sys

PRIV = re.compile(r'diagnostics off.*?; (\d+) MB private')
STAMP = re.compile(r'^\[(\d+)-(\d+)-(\d+) (\d+):(\d+):([\d.]+)\]')


def secs(line):
    m = STAMP.match(line)
    if not m:
        return None
    return int(m.group(4)) * 3600 + int(m.group(5)) * 60 + float(m.group(6))


def launch(path, after):
    t0, vals = None, []
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            t = secs(line)
            if t is None:
                continue
            if t0 is None:
                t0 = t
            m = PRIV.search(line)
            if m and t - t0 >= after:
                vals.append(int(m.group(1)))
    return vals


after = float(sys.argv[1])
for tag in sys.argv[2:]:
    for side in ('base', 'compact'):
        means = []
        for i in range(1, 6):
            v = launch(f'ab_simpsons{tag}_{side}_run{i}.log', after)
            if v:
                means.append(statistics.mean(v))
                print(f'{tag} {side} run{i}: private mean {statistics.mean(v):.0f} MB, min {min(v)}, max {max(v)}, {len(v)} periods')
        print(f'{tag} {side}: launch means {[round(x) for x in means]}, median {statistics.median(means):.0f}')
