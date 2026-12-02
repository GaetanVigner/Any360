import json, struct, sys, collections
sys.path.insert(0, 'tools')
import ppc_translate as t
title = sys.argv[1]
p = json.load(open(f'titles/{title}/pipeline.json')); image = open(p['image'], 'rb').read()
libraries = t.import_libraries(p['xex'])
sizes = {int(r[0], 16): int(r[1]) for r in json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))['rows']}
kinds = collections.Counter(); callees = collections.Counter(); ex = []
for a in sorted(sizes):
    try:
        ins = t.decode_at(image, t.discover(image, sizes, a))
    except Exception:
        continue
    bad = [i for i, f in zip(ins, ins[1:] + [None]) if not i.ends and (f is None or f.address != i.address + 4)]
    for i in bad:
        w = i.word
        k = 'bl' if i.call else f'op{w >> 26}'
        if i.call:
            imp = t.find_import(image, i.target, libraries)
            callees[imp or hex(i.target)] += 1
            k = 'bl import' if imp else 'bl'
        kinds[(k, 'last' if i is ins[-1] else 'gap')] += 1
        if len(ex) < 6 and not i.call: ex.append((hex(a), hex(i.address), f'{w:08X}'))
print(title, kinds.most_common(8)); print(callees.most_common(8)); print(ex)
