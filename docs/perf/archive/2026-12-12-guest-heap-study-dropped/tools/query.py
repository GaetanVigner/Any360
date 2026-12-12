# Candidates for the heap functions in a call graph from callgraph.py.
# Usage: python -I query.py <graph.tsv> [function ...]
import collections
import sys

graph, callers = {}, collections.defaultdict(set)
for line in open(sys.argv[1], encoding='utf-8'):
    name, lines, callees = line.rstrip('\n').split('\t')
    calls = [c for c in callees.split(',') if c]
    graph[name] = (int(lines), calls)
    for c in calls:
        callers[c.replace('__imp__', '')].add(name)


def show(f, depth=0):
    lines, calls = graph.get(f, (0, []))
    imps = [c.replace('__imp__', '') for c in calls if c.startswith('__imp__') and not c.startswith('__imp__sub_')]
    subs = [c for c in calls if c.startswith('sub_')]
    print('%s%s lines=%d callers=%d imports=%s subs=%s' % ('  ' * depth, f, lines, len(callers.get(f, ())), ','.join(imps[:8]), ','.join(subs[:8])))


if len(sys.argv) > 2:
    for f in sys.argv[2:]:
        show(f)
        print('   called by:', ','.join(sorted(callers.get(f, ()))[:20]))
    sys.exit()

print('== calling NtAllocateVirtualMemory / NtFreeVirtualMemory / MmAllocatePhysicalMemoryEx')
for imp in ('NtAllocateVirtualMemory', 'NtFreeVirtualMemory', 'MmAllocatePhysicalMemoryEx', 'MmFreePhysicalMemory'):
    for f in sorted(callers.get(imp, ())):
        show(f, 1)
print('== most distinct callers, with a critical section among their callees (or their callees\' callees)')
cs = {'__imp__RtlEnterCriticalSection', '__imp__RtlLeaveCriticalSection'}


def touches_cs(f, d=2):
    lines, calls = graph.get(f, (0, []))
    if cs & set(calls):
        return True
    return d > 0 and any(touches_cs(c, d - 1) for c in calls if c.startswith('sub_'))


ranked = sorted(graph, key=lambda f: -len(callers.get(f, ())))
n = 0
for f in ranked:
    if touches_cs(f):
        show(f, 1)
        n += 1
        if n == 30:
            break
