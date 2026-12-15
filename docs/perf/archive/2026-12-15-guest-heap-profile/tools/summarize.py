# Summary of a heap_probe.tsv: per entry, phases split by a gameplay start second.
# Usage: python -I summarize.py <heap_probe.tsv> <gameplay_from_s> [fps]
import collections
import sys

path, split = sys.argv[1], float(sys.argv[2])
fps = float(sys.argv[3]) if len(sys.argv) > 3 else 0
agg = collections.defaultdict(lambda: {'s': set(), 'calls': 0, 'ns': 0, 'ov': 0, 'slow': 0, 'bytes': 0,
                                       'sz': collections.Counter(), 'nsh': collections.Counter(), 'thr': set(), 'heaps': {}})
for line in open(path, encoding='utf-8'):
    f = line.rstrip('\n').split('\t')
    if f[0] == 't_s':
        continue
    t = float(f[0])
    a = agg[('load' if t < split else 'game', f[1])]
    a['s'].add(int(t))
    a['calls'] += int(f[2]); a['ns'] += int(f[3]); a['ov'] += int(f[4]); a['slow'] += int(f[5]); a['bytes'] += int(f[6])
    for kv in filter(None, f[7].split(',')):
        k, v = kv.split(':'); a['sz'][int(k)] += int(v)
    for kv in filter(None, f[8].split(',')):
        k, v = kv.split(':'); a['nsh'][int(k)] += int(v)
    a['thr'].update(x for x in f[9].split(',') if x)
    for kv in filter(None, f[10].split(',')):
        k, v = kv.split(':'); a['heaps'][k] = int(v)
seconds = {}
for (phase, _), a in agg.items():
    seconds[phase] = max(seconds.get(phase, 0), len(a['s']))
for key in sorted(agg):
    phase, name = key
    a = agg[key]
    sec = max(1, seconds[phase])
    c = a['calls']
    def pct(h):
        tot = sum(h.values()); acc = 0
        out = {}
        for k in sorted(h):
            acc += h[k]
            for p in (50, 90, 99):
                if p not in out and acc * 100 >= p * tot:
                    out[p] = k
        return out
    sp, npct = pct(a['sz']), pct(a['nsh'])
    print('%-4s %-22s %8.0f calls/s%s  %6.0f ns/call  %6.3f ms/s  overlap %5.2f%%  >20us %d  threads %d  size log2 p50/p90/p99 %s/%s/%s (<=256B %.0f%%)  ns log2 p50/p99 %s/%s  heaps %s' % (
        phase, name, c / sec, ('  %.1f/frame' % (c / sec / fps)) if fps else '', a['ns'] / c if c else 0, a['ns'] / sec / 1e6,
        100.0 * a['ov'] / c if c else 0, a['slow'], len(a['thr']), sp.get(50, '-'), sp.get(90, '-'), sp.get(99, '-'),
        100.0 * sum(v for k, v in a['sz'].items() if k <= 9) / c if c and a['sz'] else 0, npct.get(50, '-'), npct.get(99, '-'),
        ','.join('%s:%d' % kv for kv in sorted(a['heaps'].items(), key=lambda kv: -kv[1])[:4])))
