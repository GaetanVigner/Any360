import pathlib, re, statistics
base = pathlib.Path(__file__).parent / 'ib'
rows = {}
order = []
for p in sorted(base.glob('*.txt')):
    card, side, _ = p.stem.split('-')
    t = p.read_bytes().decode('utf-8', 'replace')
    assert '0 failing checks' in t, p.name
    for d, f, w, med, high in re.findall(r'draws (\d+) \(samples passed \d+\), fences (\d+), callback work (\d+) us: kick to the write after, median ([\d.]+) us, 99th of 100 ([\d.]+)', t):
        rows.setdefault((card, int(d), int(f), int(w)), {}).setdefault(side, []).append((float(med), float(high)))
print('| card | draws | fences | work (us) | before median (99th) | after median (99th) |')
print('|---|---|---|---|---|---|')
for key, sides in sorted(rows.items()):
    cells = []
    for side in ('before', 'after'):
        v = sides[side]
        assert len(v) == 8
        m = [a for a, _ in v]
        h = [b for _, b in v]
        cells.append('%.1f, %.1f-%.1f (%.0f-%.0f)' % (statistics.median(m), min(m), max(m), min(h), max(h)))
    print('| %s | %d | %d | %d | %s | %s |' % (key + tuple(cells)))
