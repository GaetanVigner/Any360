# Summarize alternating bench runs: python -I summ.py DIR -> per scene/lane/variant medians (and min/max) of key figures.
import json, os, re, statistics, sys
d = sys.argv[1]
rows = {}
for f in sorted(os.listdir(d)):
    m = re.match(r'(.+?)-(city|stream|exports-stream|exports|gpu|kernel|xdk|load|msaa|hdr)-([AB])-(\d+)\.json$', f)
    if not m: continue
    v, scene, lane, _ = m.groups()
    j = json.load(open(os.path.join(d, f)))
    txt = os.path.join(d, f[:-5] + '.txt')
    raw = open(txt, 'rb').read()
    t = raw.decode('utf-16') if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else raw.decode('utf-8', 'replace')
    kinds = {}
    g = re.search(r'GPU ms: (.*?); swap', t)
    if g:
        for k, val in re.findall(r'([a-z -]+?) ([0-9.]+)(?:,|$)', g.group(1)): kinds[k.strip()] = float(val)
    mc = re.search(r'memexport calls ([0-9.]+) ms', t); mn = re.search(r'memexports a frame: ([0-9.]+)', t)
    hoist = re.search(r'memexports before the pass ([0-9.]+)', t)
    rec = dict(fps=j['fps'], med=j['median_ms'], p10=j['p10_fps'], p1=j['p1_fps'], cpu=j['cpu_allowed_pct'], gpu=j['gpu_pct'],
               mb=j['private_mb'], allocs=j['per_frame']['host_allocations'], abytes=j['per_frame']['host_allocated_bytes'],
               gpu_ms=j['ms']['gpu'], rthread=j['ms']['renderer_thread'], memx=kinds.get('memexports', 0), other=kinds.get('other', 0),
               draws=kinds.get('draws', 0), hoist=float(hoist.group(1)) if hoist else 0,
               ns_call=(float(mc.group(1)) * 1e6 / float(mn.group(1))) if mc and mn and float(mn.group(1)) else 0)
    rows.setdefault((scene, lane, v), []).append(rec)
keys = ['fps', 'p1', 'p10', 'med', 'cpu', 'gpu', 'mb', 'allocs', 'abytes', 'gpu_ms', 'rthread', 'draws', 'memx', 'other', 'hoist', 'ns_call']
print('scene lane variant n ' + ' '.join(keys))
for (scene, lane, v), rs in sorted(rows.items()):
    print(f'{scene} {lane} {v} {len(rs)} ' + ' '.join(f'{statistics.median(r[k] for r in rs):.3f}' for k in keys))

