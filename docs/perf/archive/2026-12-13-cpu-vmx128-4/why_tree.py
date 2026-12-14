import collections, json, re, struct, sys
sys.path.insert(0, 'tools')
import ppc_translate as t
title = sys.argv[1]
p = json.load(open(f'titles/{title}/pipeline.json'))
image = open(p['image'], 'rb').read()
table = json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))
sizes = {int(r[0], 16): int(r[1]) for r in table['rows']}
libs = t.import_libraries(p['xex'])
done, order = set(), []
for a in sorted(sizes):
    try:
        t.translate_tree(image, sizes, a, done, order, False, libs)
    except (t.Unsupported, struct.error):
        pass
good = {a for a, _ in order}
c = collections.Counter(); ex = {}
for a in sorted(sizes):
    if a in good:
        continue
    try:
        t.translate_tree(image, sizes, a, set(), [], False, libs)
        m = 'ok alone'
    except t.Unsupported as e:
        m = re.sub(r'[0-9A-F]{8}', 'X', str(e))[:100]
    except Exception as e:
        m = type(e).__name__ + ' ' + str(e)[:60]
    c[m] += 1; ex.setdefault(m, f'{a:08X}')
for m, n in c.most_common(20):
    print(n, m, ex[m])
