# Summarizes an alternated micro-bench folder (drawab.ps1): median and runs of each line's number, base vs after.
import re, glob, statistics, sys, os, json
d = sys.argv[1]
pats = [('gfx_draw_bench', re.compile(r'^gfx_draw_bench: (\w+)\s+\d+ draws x \d+ frames(?:, (timers off|floor))?[^:]*: (?:Draw )?(\d+) ns')),
        ('gfx_cp_packet_tests', re.compile(r'^\s+((?:SET_CONSTANT|DRAW_INDX|NOP|type-0).*?)\s{2,}(\d+\.\d+)\s')),
        ('gfx_submit_tests', re.compile(r'^gfx_submit_tests --bench: (\d thread\(s\)), (?:2500 draws a frame: hand-off ([\d.]+)|diagnostics off: frame [\d.]+ ms \(([\d.]+) ns a draw)'))]
res = {}
for f in glob.glob(d + '/gfx_*.txt'):
    base = os.path.basename(f)[:-4]
    tool, var, run = base.rsplit('-', 2)
    for line in open(f, encoding='utf-8', errors='replace'):
        for t, p in pats:
            if t != tool: continue
            m = p.match(line)
            if not m: continue
            if t == 'gfx_draw_bench': key, val = f'{m.group(1)} {m.group(2) or "timers on"}', m.group(3)
            elif t == 'gfx_cp_packet_tests': key, val = m.group(1).strip(), m.group(2)
            else: key, val = f'{m.group(1)} ' + ('hand-off' if m.group(2) else 'diag off ns/draw'), m.group(2) or m.group(3)
            res.setdefault((tool, key), {}).setdefault(var, []).append(float(val))
for (tool, key), v in sorted(res.items()):
    vs = sorted(v)
    a, b = v.get('base', []), v.get([x for x in v if x != 'base'][0] if len(v) > 1 else 'base', [])
    if not a or not b: continue
    ma, mb = statistics.median(a), statistics.median(b)
    print(f'{tool:20} {key:55} base {ma:8.2f}  after {mb:8.2f}  ({ma / mb:.2f}x)   base {sorted(a)}  after {sorted(b)}')
ex = {}
for f in glob.glob(d + '/*.json'):
    scene, var, run = os.path.basename(f)[:-5].rsplit('-', 2)
    j = json.load(open(f)); ex.setdefault((scene, var), []).append((j['p1_fps'], j['p10_fps'], j['fps']))
for (scene, var), xs in sorted(ex.items()):
    print(scene, var, 'p1', sorted(round(x[0], 1) for x in xs), 'median p1', round(statistics.median(x[0] for x in xs), 1), 'p10', round(statistics.median(x[1] for x in xs), 1), 'fps', round(statistics.median(x[2] for x in xs), 1))
