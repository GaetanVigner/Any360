import json, statistics, sys, pathlib
d = pathlib.Path(sys.argv[1])
scenes = sorted({f.stem.rsplit('_', 1)[0] for f in d.glob('*.json')})
for s in scenes:
    print(s)
    for v in ['base', 'base2', 'new', 'nodirect']:
        r = []
        for f in sorted(d.glob(f'{s}_{v}-*.json')):
            try: r.append(json.loads(f.read_text()))
            except ValueError: pass
        if not r: continue
        p1 = [x['p1_fps'] for x in r]
        print(f"  {v:9} n={len(r)} fps {statistics.median(x['fps'] for x in r):7.1f}  p10 {statistics.median(x['p10_fps'] for x in r):7.1f}  p1 {statistics.median(p1):7.1f}  p1 runs {[round(x) for x in p1]}  tex {statistics.median(x['ms']['textures'] for x in r):.3f}")
