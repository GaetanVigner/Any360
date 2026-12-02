import json, struct, sys, collections, re
sys.path.insert(0, 'tools')
import ppc_translate as t
for title in sys.argv[1:]:
    p = json.load(open(f'titles/{title}/pipeline.json'))
    image = open(p['image'], 'rb').read()
    libraries = t.import_libraries(p['xex'])
    sizes = {int(r[0], 16): int(r[1]) for r in json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))['rows']}
    callees, reason = {}, {}
    for a in sorted(sizes):
        ins = None
        try:
            ins = t.decode_at(image, t.discover(image, sizes, a))
            helpers = {i.target: h for i in ins if i.target is not None and (h := t.find_helper(image, i.target))}
            imports = {i.target: m for i in ins if i.target is not None and i.target not in sizes and (m := t.find_import(image, i.target, libraries))}
            cs = [i.target for i in ins if i.call] + [i.target for i in ins if i.target is not None and not i.call and (i.target in sizes)]
            callees[a] = [c for c in cs if c not in helpers and c not in imports and c != a]
            t.function_body('x', ins, sizes, helpers, imports)
        except (t.Unsupported, struct.error) as e:
            reason[a] = re.sub(r'[0-9A-Fa-f]{8}', 'X', str(e))[:60]
            callees.setdefault(a, [])
    def whole(fixed):
        good = {a for a in sizes if a not in reason or reason[a] in fixed}
        changed = True
        while changed:
            changed = False
            for a in list(good):
                if any(c not in good for c in callees.get(a, [])):
                    good.discard(a); changed = True
        return len(good)
    base = whole(set())
    counts = collections.Counter(reason.values())
    nonvec = [r for r in counts if not r.startswith('vector') and 'opcode 4' not in r]
    print(f'{title}: whole {base}/{len(sizes)}')
    for r, gain in sorted(((r, whole({r}) - base) for r in nonvec), key=lambda x: -x[1])[:12]:
        print(f'  +{gain:6}  ({counts[r]} functions) {r}')
    vec = [r for r in counts if r not in nonvec]
    print(f'  all non-vector fixed: +{whole(set(nonvec)) - base}; all fixed: +{whole(set(counts)) - base}')
