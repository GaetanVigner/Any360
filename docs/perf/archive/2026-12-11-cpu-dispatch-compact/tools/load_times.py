import glob, re, statistics, sys
from datetime import datetime

TS = re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\]')


def stamp(line):
    m = TS.match(line)
    return datetime.strptime(m.group(1), '%Y-%m-%d %H:%M:%S.%f') if m else None


def times(path):
    first = table = after = None
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            t = stamp(line)
            if not t:
                continue
            if first is None:
                first = t
            if table is not None and after is None:
                after = t
                break
            if 'Function table initialized' in line:
                table = t
    if None in (first, table, after):
        return None
    return (table - first).total_seconds() * 1000, (after - table).total_seconds() * 1000


title = sys.argv[1]
d = sys.argv[2]
for variant in ('base', 'compact'):
    rows = [times(p) for p in sorted(glob.glob(f'{d}/ab_{title}_{variant}_run*.log'))]
    rows = [r for r in rows if r]
    if not rows:
        print(title, variant, 'no runs')
        continue
    a = [r[0] for r in rows]
    b = [r[1] for r in rows]
    print(f'{title} {variant}: {len(rows)} runs, start->table init median {statistics.median(a):.0f} ms, '
          f'table init->next line median {statistics.median(b):.0f} ms (all: {", ".join(f"{x:.0f}" for x in b)})')
