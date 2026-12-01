import collections, json, re, sys
sys.path.insert(0, 'tools')
import ppc_translate as t, ppc_model
LABEL = re.compile(r'^loc_([0-9A-F]+):', re.M)
for title in sys.argv[1:]:
    p = json.load(open(f'titles/{title}/pipeline.json')); im = open(p['image'], 'rb').read()
    sizes = {int(r[0], 16): r[1] for r in json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))['rows']}
    found = ppc_model.functions(p['generated'])
    c = collections.Counter(); bad = collections.defaultdict(list)
    for a in sorted(sizes):
        body = found.get(f'{a:08X}', '')
        words = len(re.findall(r'^\t// [a-z]', body, re.M))
        try:
            addrs = t.discover(im, sizes, a)
        except t.Unsupported as e:
            k = ('refused', re.sub(r'[0-9A-F]{8}', 'X', str(e)))
            c[k] += 1; continue
        targets = set()
        for w_a in addrs:
            w = t.word_at(im, t.IMAGE_BASE, w_a)
            if (w >> 26) in (16, 18) and not w & 1:
                x = t.branch_target(w, w_a)
                if x in addrs and not (x != a and x in sizes): targets.add(x)
        k = ('count ok' if len(addrs) == words else 'count differs', 'gaps' if addrs[-1] - a != 4 * (len(addrs) - 1) else 'contiguous')
        c[k] += 1
        if k[0] != 'count ok' and len(bad[k]) < 6: bad[k].append((hex(a), len(addrs), words))
    print(title, sorted(c.items(), key=lambda x: -x[1]), dict(bad))
