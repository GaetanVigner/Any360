import pathlib, re, statistics, sys

runs = pathlib.Path(__file__).parent / 'runs'


def text(p):
    raw = p.read_bytes()
    return raw.decode('utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8', 'replace')


def last(pattern, t):
    found = re.findall(pattern, t)
    return found[-1] if found else None


groups = {}
missing = []
for p in sorted(runs.glob('o*-*.txt')):
    m = re.match(r'(on|off)-(.+)-(NVIDIA|Radeon)-(read|kept|before|after)-(\d+)\.txt$', p.name)
    if not m:
        continue
    kind, capture, gpu, side, _ = m.groups()
    t = text(p)
    kicks = last(r'ms running the kicks \(([\d.]+) ms a frame', t)
    if kicks is None:
        missing.append(p.name)
        continue
    cp = last(r'([\d.]+) ms a frame on the command processor', t)
    renderer = last(r"thread, ([\d.]+) on the renderer's", t)
    card = last(r'GPU ([\d.]+) ms a frame running batches', t)
    batches = last(r'a frame over every pass: ([\d.]+) batches', t)
    held = last(r'held for small resolves, the last pass: (\d+) signals on (\d+) batches, ([\d.]+) ms', t)
    groups.setdefault((kind, capture, gpu), {}).setdefault(side, []).append(
        (float(kicks), float(cp or 0), float(renderer or 0), float(card or 0), float(batches or 0), held))


def span(values):
    return '/'.join('%.2f' % v for v in values)


print('%-4s %-52s %-6s %-6s %-22s %-22s %-22s %-14s %s' %
      ('run', 'capture', 'card', 'side', 'kicks ms a frame', 'renderer ms a frame', 'GPU ms a frame', 'batches', 'held'))
for (kind, capture, gpu), sides in sorted(groups.items()):
    for side in ('before', 'after', 'read', 'kept'):
        rows = sides.get(side)
        if not rows:
            continue
        held = rows[0][5]
        print('%-4s %-52s %-6s %-6s %-22s %-22s %-22s %-14s %s' %
              (kind, capture, gpu, side, span(r[0] for r in rows), span(r[2] for r in rows), span(r[3] for r in rows),
               span({r[4] for r in rows}), '%s on %s batches, %s ms' % held if held else '-'))
print()
for (kind, capture, gpu), sides in sorted(groups.items()):
    a, b = ('before', 'after') if kind == 'off' else ('read', 'kept')
    if a in sides and b in sides:
        for i, name in ((0, 'kicks'), (2, 'renderer'), (3, 'GPU')):
            x, y = (statistics.mean(r[i] for r in sides[s]) for s in (a, b))
            if x:
                print('%s %s %s %s: %.2f -> %.2f (%+.1f%%)' % (kind, capture, gpu, name, x, y, 100 * (y - x) / x))

packets = {}
for p in sorted(runs.glob('packets-*.txt')):
    side, n = p.stem.rsplit('-', 2)[1:]
    for name, ns in re.findall(r'^\s+((?:SET|LOAD_ALU)_CONSTANT[^\n]*?\))\s+([\d.]+)', text(p), re.M):
        packets.setdefault((name, side), {}).setdefault(n, []).append(float(ns))
print()
print('packet bench, ns a packet, timers off: the best of each of 4 alternated launches')
for (name, side), launches in sorted(packets.items()):
    print('%-52s %-6s %s' % (name, side, span(min(v) for v in launches.values())))
if missing:
    print('no timing line:', ' '.join(missing))
