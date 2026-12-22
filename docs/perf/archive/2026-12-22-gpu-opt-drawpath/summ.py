# Summarizes a fullbench.ps1 output folder: per lane and scene, medians of the runs before/after, lows first,
# a Mann-Whitney U (two-sided, normal approximation) on 1% lows and FPS, and pm4 hashes/draws a frame compared.
import json, sys, glob, os, statistics, math
def mwu(a, b):
    n1, n2 = len(a), len(b)
    if not n1 or not n2: return float('nan')
    r = sorted([(v, 0) for v in a] + [(v, 1) for v in b])
    ranks = {}
    i = 0
    while i < len(r):
        j = i
        while j < len(r) and r[j][0] == r[i][0]: j += 1
        for k in range(i, j): ranks.setdefault(k, (i + j + 1) / 2)
        i = j
    ra = sum(ranks[k] for k, (v, g) in enumerate(r) if g == 0)
    u = ra - n1 * (n1 + 1) / 2
    mu, sd = n1 * n2 / 2, math.sqrt(n1 * n2 * (n1 + n2 + 1) / 12)
    z = (u - mu) / sd if sd else 0
    return math.erfc(abs(z) / math.sqrt(2))
out = sys.argv[1]
rows = []
for lane in sorted(os.listdir(out)):
    d = os.path.join(out, lane)
    if not os.path.isdir(d): continue
    scenes = sorted({os.path.basename(f).rsplit('-', 2)[0] for f in glob.glob(d + '/*-before-*.json')})
    print(f'### Lane {lane}\n')
    print('| scene | runs | 1% low before / after | 10% low before / after | FPS before / after | median ms before / after | CPU % | GPU % | MB | draws ms (CPU) | p (1% low, FPS) | pm4 hash / draws a frame |')
    print('|---|---|---|---|---|---|---|---|---|---|---|---|')
    for s in scenes:
        v = {}
        for var in ('before', 'after'):
            v[var] = [json.load(open(f)) for f in sorted(glob.glob(f'{d}/{s}-{var}-*.json'))]
        def med(var, key, sub=None):
            xs = [(j[key][sub] if sub else j[key]) for j in v[var] if (j.get(key) is not None)]
            xs = [x for x in xs if isinstance(x, (int, float))]
            return statistics.median(xs) if xs else float('nan'), xs
        def cell(key, sub=None, fmt='{:.1f}'):
            b, _ = med('before', key, sub); a, _ = med('after', key, sub)
            return f'{fmt.format(b)} / {fmt.format(a)} ({(a / b - 1) * 100:+.1f}%)' if b == b and b else f'{b} / {a}'
        _, p1b = med('before', 'p1_fps'); _, p1a = med('after', 'p1_fps')
        _, fb = med('before', 'fps'); _, fa = med('after', 'fps')
        hb = {j['pm4_hash'] for j in v['before']}; ha = {j['pm4_hash'] for j in v['after']}
        db = statistics.median(j['per_frame']['draws'] for j in v['before']); da = statistics.median(j['per_frame']['draws'] for j in v['after'])
        hs = 'same' if hb == ha else f'{sorted(hb)} vs {sorted(ha)}'
        print(f"| {s} | {len(v['before'])}/{len(v['after'])} | {cell('p1_fps')} | {cell('p10_fps')} | {cell('fps')} | {cell('median_ms', fmt='{:.3f}')} | {cell('cpu_pct')} | {cell('gpu_pct')} | {cell('private_mb', fmt='{:.0f}')} | {cell('ms', 'draws', '{:.3f}')} | {mwu(p1b, p1a):.3f}, {mwu(fb, fa):.3f} | {hs}; {db:.0f} / {da:.0f} |")
    print()
