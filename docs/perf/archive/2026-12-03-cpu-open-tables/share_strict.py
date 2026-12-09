import json
import re
import struct
import sys

sys.path.insert(0, sys.argv[1])
import ppc_translate as t

CALL = re.compile(r'ANY360_CPU_CALL_EXTERNAL\(ctx, base, ([0-9A-F]{8})\)')
for title in sys.argv[2:]:
    p = json.load(open(f'titles/{title}/pipeline.json'))
    image = open(p['image'], 'rb').read()
    libraries = t.import_libraries(p['xex'])
    table = json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))
    sizes = {int(r[0], 16): int(r[1]) for r in table['rows']}
    callees = {}
    for a in sorted(sizes):
        order = []
        try:
            t.translate_tree(image, sizes, a, set(), order, False, libraries, bound=set())
        except (t.Unsupported, struct.error, IndexError, KeyError):
            continue
        text = '\n'.join(line for _, body in order for line in body)
        callees[a] = {int(c, 16) for c in CALL.findall(text)}
    good = set(callees)
    changed = True
    while changed:
        changed = False
        for a in list(good):
            if any(c not in good for c in callees[a]):
                good.discard(a)
                changed = True
    print(title, 'own code ok', len(callees), 'strict', len(good), 'of', len(sizes),
          f'{100 * len(good) / len(sizes):.1f}%',
          f'{100 * sum(sizes[a] for a in good) / sum(sizes.values()):.1f}% of instructions', flush=True)
