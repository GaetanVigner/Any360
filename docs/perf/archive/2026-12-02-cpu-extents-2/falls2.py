import json, sys, collections
sys.path.insert(0, 'tools')
import ppc_translate as t
title = sys.argv[1]
p = json.load(open(f'titles/{title}/pipeline.json')); image = open(p['image'], 'rb').read()
sizes = {int(r[0], 16): int(r[1]) for r in json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))['rows']}
memo = {}
def returns(a, stack=()):
    """True when a may return: a blr / bclr / bctr reachable, a tail call to a function that may return, or unknown."""
    if a in memo: return memo[a]
    if a in stack: return False
    try:
        ins = t.decode_at(image, t.discover(image, sizes, a))
    except Exception:
        memo[a] = True; return True
    r = False
    for i in ins:
        w = i.word
        if (w >> 26) == 19 and not w & 1: r = True; break
        if i.target is not None and not i.call and i.target in sizes and i.target != a:
            if returns(i.target, stack + (a,)): r = True; break
        if i.target is not None and not i.call and i.target not in sizes and t.find_helper(image, i.target): r = True; break
    if not r:
        last = ins[-1]
        if last.call and not last.ends and (last.target not in sizes or returns(last.target, stack + (a,))): r = True
    memo[a] = r; return r
c = collections.Counter()
for a in sorted(sizes):
    try: ins = t.decode_at(image, t.discover(image, sizes, a))
    except Exception: continue
    last = ins[-1]
    if last.ends: continue
    nxt = last.address + 4
    if not last.call: c['not a call'] += 1; continue
    c[('callee returns' if (last.target not in sizes or returns(last.target)) else 'callee never returns',
       'next word starts a function' if nxt in sizes else 'next word is no function start')] += 1
print(title, c)
