"""Tables of a gpu-fn-writeback full bench folder: per scene and variant, means over the launches of FPS, median ms,
10%/1% lows, CPU%, GPU%, private MB, watched writes and write-back ms a frame; and the checks that failed (before vs
after). Usage: python -I table.py <folder> [--md]"""
import glob, json, os, re, statistics, sys

folder = sys.argv[1]
md = '--md' in sys.argv


def text(path):
    raw = open(path, 'rb').read()
    if raw[:2] in (b'\xff\xfe', b'\xfe\xff') or raw[1:2] == b'\x00':
        return raw.decode('utf-16', errors='replace')
    return raw.decode('utf-8', errors='replace')


rows = {}
checks = {}
for log in sorted(glob.glob(os.path.join(folder, '*-*-[0-9].log'))):
    name = os.path.basename(log)[:-4]
    m = re.match(r'(.+)-(before|after)-(\d+)$', name)
    if not m:
        continue
    scene, variant, _ = m.groups()
    t = text(log)
    r = {}
    f = re.search(r'any360_bench: ([\d.]+) FPS, median ([\d.]+) ms, 10% low ([\d.]+) FPS, 1% low ([\d.]+) FPS', t)
    if not f:
        continue
    r['fps'], r['median'], r['p10'], r['p1'] = map(float, f.groups())
    u = re.search(r'any360_bench: CPU (\d+)% of a core, (\d+)% of the.*?GPU (\d+)% \(system', t)
    if u:
        r['cpu'], r['cpu_allowed'], r['gpu'] = map(float, u.groups())
    p = re.search(r'private ([\d.]+) MB \(peak', t)
    if p:
        r['mb'] = float(p.group(1))
    jpath = log[:-4] + '.json'
    if os.path.exists(jpath):
        try:
            j = json.load(open(jpath))
            r['watched'] = j.get('per_frame', {}).get('watched_writes')
        except Exception:
            pass
    w = re.findall(r'written back later ([\d.]+) in ([\d.]+) ms', t)
    if w:
        r['wb_n'], r['wb_ms'] = float(w[-1][0]), float(w[-1][1])
    g = re.findall(r'write-backs ([\d.]+), other', t)
    if g:
        r['wb_gpu'] = float(g[-1])
    rows.setdefault((scene, variant), []).append(r)
    failed = tuple(sorted(set(re.findall(r'check (.{0,70}?)[ :(].*?FAILED', t))))
    wrong = re.findall(r'wrong ([\d/ ]+)\)', t)
    checks.setdefault((scene, variant), set()).add((failed, tuple(wrong[-1:])))

scenes = []
for s, _ in rows:
    if s not in scenes:
        scenes.append(s)


def mean(rs, k):
    v = [r[k] for r in rs if r.get(k) is not None]
    return statistics.mean(v) if v else float('nan')


cols = [('fps', 'FPS', 1), ('median', 'median ms', 3), ('p10', '10% low', 1), ('p1', '1% low', 1), ('cpu_allowed', 'CPU% allowed', 0),
        ('gpu', 'GPU%', 0), ('mb', 'MB', 0), ('watched', 'watched writes/frame', 1), ('wb_ms', 'write-back CPU ms', 4),
        ('wb_gpu', 'write-back GPU ms', 4)]
sep = ' | '
print(sep.join(['scene', 'variant', 'n'] + [c[1] for c in cols]))
if md:
    print('|'.join(['---'] * (3 + len(cols))))
worse = []
for s in scenes:
    for v in ('before', 'after'):
        rs = rows.get((s, v), [])
        print(sep.join([s, v, str(len(rs))] + [f'{mean(rs, k):.{d}f}' for k, _, d in cols]))
    b, a = rows.get((s, 'before'), []), rows.get((s, 'after'), [])
    if b and a:
        d = {k: (mean(a, k) / mean(b, k) - 1) * 100 if mean(b, k) else float('nan') for k in ('fps', 'p10', 'p1')}
        print(sep.join([s, 'after/before %', '', f"{d['fps']:+.1f}%", '', f"{d['p10']:+.1f}%", f"{d['p1']:+.1f}%"]))
        for k in ('p10', 'p1'):
            if d[k] < -2:
                worse.append(f'{s} {k} {d[k]:+.1f}%')
print()
print('lows more than 2% worse:', worse or 'none')
print()
for s in scenes:
    b, a = checks.get((s, 'before'), set()), checks.get((s, 'after'), set())
    print(f'checks {s}: before {sorted(b)} | after {sorted(a)}')
