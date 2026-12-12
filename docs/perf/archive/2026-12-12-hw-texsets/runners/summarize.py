"""Summarize a fullbench.ps1 folder: per scene, before vs after, the mean over rounds of FPS, median ms, 10%/1% lows,
CPU%, GPU%, private MB, and the submit counter (ms a frame). Usage: python -I summarize.py DIR [LABEL]"""
import json, os, statistics, sys

d = sys.argv[1]
label = sys.argv[2] if len(sys.argv) > 2 else os.path.basename(d)
MEDIAN = '--median' in sys.argv
runs = {}
for name in os.listdir(d):
    if not name.endswith('.json'):
        continue
    scene, variant, rnd = name[:-5].rsplit('-', 2)
    try:
        j = json.load(open(os.path.join(d, name)))
    except Exception:
        continue
    runs.setdefault(scene, {}).setdefault(variant, []).append(j)

keys = [('fps', 'avg FPS', 1), ('median_ms', 'median ms', -1), ('p10_fps', '10% low', 1), ('p1_fps', '1% low', 1),
        ('cpu_pct', 'CPU %', -1), ('gpu_pct', 'GPU %', 0), ('private_mb', 'MB', -1)]
print(f'### {label} ({"median" if MEDIAN else "mean"} of runs)\n')
print('| scene | runs | ' + ' | '.join(f'{h} before / after (delta)' for _, h, _ in keys) + ' | submit ms before / after |')
print('|---|---|' + '---|' * len(keys) + '---|')
worse = []
for scene in sorted(runs):
    b, a = runs[scene].get('before', []), runs[scene].get('after', [])
    if not b or not a:
        continue
    cells = []
    for k, h, sign in keys:
        agg = statistics.median if MEDIAN else statistics.mean
        vb = agg([x.get(k, 0) for x in b])
        va = agg([x.get(k, 0) for x in a])
        delta = (va - vb) / vb * 100 if vb else 0
        cells.append(f'{vb:.4g} / {va:.4g} ({delta:+.1f}%)')
        if k in ('p10_fps', 'p1_fps') and delta < -2:
            worse.append(f'{scene} {h} {delta:+.1f}%')
    sb = statistics.mean(x['ms'].get('submit', 0) for x in b)
    sa = statistics.mean(x['ms'].get('submit', 0) for x in a)
    print(f'| {scene} | {len(b)}/{len(a)} | ' + ' | '.join(cells) + f' | {sb:.4f} / {sa:.4f} |')
print()
print('lows worse than -2%: ' + (', '.join(worse) if worse else 'none'))
