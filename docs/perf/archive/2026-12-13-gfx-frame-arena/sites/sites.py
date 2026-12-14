"""Symbolize and summarize the diagnostic call-site table (diag_alloc_sites.inc).

usage: python -I sites.py SITES.txt LLVM_SYMBOLIZER [TOP]
Each line: count bytes module+0xrva ... ; groups by the first frame outside the C++ runtime/allocator, prints the top
sites by bytes and by count with their share and the frame chain.
"""
import collections
import subprocess
import sys

path, symbolizer = sys.argv[1], sys.argv[2]
top = int(sys.argv[3]) if len(sys.argv) > 3 else 25
rows = []
elapsed = None
with open(path, encoding='utf-8', errors='replace') as f:
    for line in f:
        if line.startswith('#'):
            parts = line.split()
            elapsed = int(parts[2])
            continue
        parts = line.split()
        if len(parts) < 3:
            continue
        rows.append((int(parts[0]), int(parts[1]), parts[2:]))

# Symbolize every distinct module+rva through llvm-symbolizer (one process per module).
by_module = collections.defaultdict(set)
for _, _, frames in rows:
    for fr in frames:
        mod, _, rva = fr.rpartition('+')
        by_module[mod].add(rva)
names = {}
for mod, rvas in by_module.items():
    if mod == '?' or not mod.lower().endswith(('.exe', '.dll')):
        continue
    rv = sorted(rvas)
    # llvm-symbolizer takes image-relative addresses with --relative-address
    try:
        out = subprocess.run([symbolizer, '--obj=' + mod, '--relative-address', '--functions=short', '--no-inlines'],
                             input='\n'.join(rv), capture_output=True, text=True, timeout=600).stdout
    except Exception as e:  # noqa: BLE001
        print('symbolizer failed for', mod, e)
        continue
    blocks = [b for b in out.split('\n\n') if b.strip()]
    for r, b in zip(rv, blocks):
        ls = b.strip().split('\n')
        fn = ls[0] if ls else '?'
        loc = ls[1].rsplit('\\', 1)[-1] if len(ls) > 1 else ''
        names[mod + '+' + r] = f'{fn} ({loc})'
    print(f'# {mod}: {len(rv)} addresses', file=sys.stderr)

SKIP = ('operator new', 'std::', 'Allocate', 'malloc', '_Allocate', 'allocator', '_Construct', '_Emplace', '_Resize',
        '_Reallocate', '_Buy', 'basic_string', 'vector<', 'unique_ptr', 'make_unique', '__std', 'deque', 'unordered_',
        '_Hash', 'list<', 'function<', '_Insert', 'resize', 'push_back', 'emplace', 'assign', 'reserve')


def site(frames):
    chain = [names.get(fr, fr.rsplit('\\', 1)[-1]) for fr in frames]
    for c in chain:
        if not any(s in c.split(' (')[0] for s in SKIP):
            return c, chain
    return chain[-1] if chain else '?', chain


agg = collections.defaultdict(lambda: [0, 0, None])
tc = tb = 0
for c, b, frames in rows:
    s, chain = site(frames)
    a = agg[s]
    a[0] += c
    a[1] += b
    if a[2] is None:
        a[2] = chain
    tc += c
    tb += b
print(f'elapsed_ms {elapsed}  allocations {tc}  bytes {tb}  sites {len(agg)}')
for key, label in ((1, 'bytes'), (0, 'count')):
    print(f'\n== top by {label}')
    for s, (c, b, chain) in sorted(agg.items(), key=lambda kv: -kv[1][key])[:top]:
        print(f'{100*b/max(tb,1):5.1f}% B {100*c/max(tc,1):5.1f}% N  {c:9d} {b:13d}  {s}')
        print('        ' + ' <- '.join(x.split(' (')[0][:60] for x in chain[:5]))
