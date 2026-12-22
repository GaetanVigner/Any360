"""Summarise bench JSONs of a lane dir: medians over the r* runs (FPS, median ms, 10%/1% lows, CPU%, GPU%, MB) and the
renderer's ms a frame; the packets run's packet table. usage: python -I parse_bench.py <lane dir> [baseline dir]"""
import json, sys, os, glob, statistics

def load(d, scene, pattern):
    return [json.load(open(f)) for f in sorted(glob.glob(os.path.join(d, pattern % scene)))]

d = sys.argv[1]
base = sys.argv[2] if len(sys.argv) > 2 else None
for scene in ('city', 'gpu', 'exports'):
    runs = load(d, scene, '%s-r*.json')
    if not runs:
        continue
    med = lambda k: statistics.median(r[k] for r in runs)
    print('== %s (%s, %s, %d runs)' % (scene, runs[0]['any360'], runs[0]['device'], len(runs)))
    print('   FPS %.1f (runs %s), median %.3f ms, 10%% low %.1f, 1%% low %.1f, CPU %.0f%%, GPU %.0f%%, %.0f MB' % (
        med('fps'), ', '.join('%.0f' % r['fps'] for r in runs), med('median_ms'), med('p10_fps'), med('p1_fps'),
        med('cpu_pct'), med('gpu_pct'), med('private_mb')))
    ms = {k: statistics.median(r['ms'][k] for r in runs) for k, v in runs[0]['ms'].items() if isinstance(v, (int, float))}
    print('   ms a frame: ' + ', '.join('%s %.3f' % (k, v) for k, v in ms.items()))
    pf = {k: statistics.median(r['per_frame'][k] for r in runs) for k in ('draws', 'resolves', 'texture_uploads', 'watched_writes', 'host_allocations', 'host_allocated_bytes')}
    print('   per frame: ' + ', '.join('%s %.1f' % kv for kv in pf.items()))
    for k in ('gpu_kinds', 'gpu_ms_by_kind'):
        if k in runs[0]:
            print('   %s: %s' % (k, runs[0][k]))
    pk = load(d, scene, '%s-packets.json')
    if pk:
        print('   packets: %s' % pk[0]['ms'].get('packets'))
        print('   packets run ms: draws %.3f renderer_thread %.3f command_processor %.3f' % (
            pk[0]['ms']['draws'], pk[0]['ms']['renderer_thread'], pk[0]['ms']['command_processor']))
    if base:
        b = [json.load(open(f)) for f in glob.glob(os.path.join(base, scene + ('.json' if 'A' in d[-2:] else '-small.json')))]
        if b:
            b = b[0]
            print('   baseline %s: FPS %.1f, 1%% low %.1f, draws ms %.3f, renderer_thread %.3f, gpu %.3f' % (
                b['any360'], b['fps'], b['p1_fps'], b['ms']['draws'], b['ms']['renderer_thread'], b['ms']['gpu']))
