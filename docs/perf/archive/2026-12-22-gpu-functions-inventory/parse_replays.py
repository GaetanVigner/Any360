"""Summarise gfx_replay runs: last pass GPU ms a frame (total and by kind, divided by the frames presented a pass),
CPU (command processor, renderer thread) and the top pixel shaders of the ANY360_DRAW_TIMING run.
usage: python -I parse_replays.py <lane dir>"""
import re, sys, os, statistics, glob, collections

d = sys.argv[1]
runs = collections.defaultdict(list)
for f in sorted(glob.glob(os.path.join(d, 'replay-*.txt'))):
    m = re.match(r'replay-(.+)-(r\d+|timing)\.txt', os.path.basename(f))
    if not m:
        continue
    cap, kind = m.groups()
    text = open(f, encoding='utf-8', errors='replace').read()
    passes = re.findall(r'pass (\d+): GPU ([\d.]+) ms a frame running batches', text)
    kinds = re.findall(r'pass (\d+): GPU ms a frame by kind: (.*)', text)
    cpu = re.findall(r'pass (\d+): ([\d.]+) ms a frame on the command processor\'s thread, ([\d.]+) on the renderer\'s', text)
    kicks = re.findall(r'pass (\d+): ([\d.]+) ms running the kicks', text)
    pres = re.search(r'(\d+) presented', text)
    draws = re.search(r': (\d+) draws, (\d+) skipped, (\d+) failed; (\d+) resolves', text)
    if not passes or not pres:
        print(f'{os.path.basename(f)}: no result')
        continue
    npass = len(passes)
    frames = int(pres.group(1)) / npass
    last = float(passes[-1][1]) / frames
    by_kind = {}
    for k, v in re.findall(r'([A-Za-z0-9 ]+?) ([\d.]+)(?= |$)', kinds[-1][1]):
        by_kind[k.strip()] = float(v) / frames
    entry = dict(gpu=last, kinds=by_kind, frames=frames, cp=float(cpu[-1][1]) / frames, rt=float(cpu[-1][2]) / frames,
                 kick=float(kicks[-1][1]) / frames, draws=int(draws.group(1)) / npass / frames if draws else 0,
                 resolves=int(draws.group(4)) / npass / frames if draws else 0, text=text)
    runs[(cap, 'timing' if kind == 'timing' else 'fps')].append(entry)

for (cap, kind), es in sorted(runs.items()):
    if kind == 'fps':
        def med(key):
            return statistics.median(e[key] for e in es)
        print('== %s: %d runs, %.0f frames a pass, %.0f draws, %.1f resolves a frame' % (cap, len(es), es[0]['frames'], med('draws'), med('resolves')))
        print('   GPU %.2f ms a frame (runs %s); kicks %.2f ms; command processor %.2f ms, renderer thread %.2f ms a frame' % (
            med('gpu'), ', '.join('%.2f' % e['gpu'] for e in es), med('kick'), med('cp'), med('rt')))
        keys = list(es[0]['kinds'].keys())
        print('   by kind: ' + ', '.join('%s %.2f' % (k, statistics.median(e['kinds'].get(k, 0) for e in es)) for k in keys))
    else:
        e = es[0]
        m = re.search(r'draw time by pixel shader \(([\d.]+) ms in all, (\d+) shaders\)', e['text'])
        if m:
            npass = len(re.findall(r'pass \d+: GPU', e['text']))
            print('   timing run (%s): draw time %.2f ms a frame over %s shaders' % (cap, float(m.group(1)) / npass / e['frames'], m.group(2)))
            for ps, pct, ms, dr, us in re.findall(r'gfx_replay:\s+ps ([0-9A-F]+) \(vs [0-9A-F]+\)\s+([\d.]+)%\s+([\d.]+) ms\s+(\d+) draws\s+([\d.]+) us a draw', e['text'])[:8]:
                print('     ps %s %s%% %.3f ms/frame, %.1f draws/frame, %s us a draw' % (ps, pct, float(ms) / npass / e['frames'], int(dr) / npass / e['frames'], us))
