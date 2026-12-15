# Entry points into a code range: functions inside it called from outside, with their outside callers count.
# Usage: python -I entries.py <graph.tsv> <lo hex> <hi hex> [extra function ...]
import collections
import sys

lo, hi = int(sys.argv[2], 16), int(sys.argv[3], 16)
graph, callers = {}, collections.defaultdict(set)
for line in open(sys.argv[1], encoding='utf-8'):
    name, lines, callees = line.rstrip('\n').split('\t')
    calls = [c.replace('__imp__', '') for c in callees.split(',') if c]
    graph[name] = (int(lines), calls)
    for c in calls:
        callers[c].add(name)


def inside(f):
    return f.startswith('sub_') and lo <= int(f[4:], 16) < hi


for f in sorted(graph):
    if not inside(f):
        continue
    out = sorted(c for c in callers.get(f, ()) if not inside(c))
    imps = [c for c in graph[f][1] if not c.startswith('sub_')]
    if out:
        print('%s lines=%d outside_callers=%d imports=%s e.g. %s' % (f, graph[f][0], len(out), ','.join(imps[:6]), ','.join(out[:6])))
for f in sys.argv[4:]:
    lines, calls = graph.get(f, (0, []))
    print('%s lines=%d callers=%d calls=%s' % (f, lines, len(callers.get(f, ())), ','.join(calls[:12])))
