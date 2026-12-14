import collections
import json
import re
import struct
import sys
from pathlib import Path

tools = sys.argv[1]
out = Path(sys.argv[2])
sys.path.insert(0, tools)
import ppc_translate as t

counts = collections.defaultdict(collections.Counter)
instances = {}
reasons = collections.defaultdict(collections.Counter)
examples = collections.defaultdict(dict)
lines = []
for title in ('mirrorsedge', 'crackdown'):
    p = json.load(open(f'titles/{title}/pipeline.json'))
    image = open(p['image'], 'rb').read()
    table = json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))
    sizes = {int(r[0], 16): int(r[1]) for r in table['rows']}
    libs = t.import_libraries(p['xex'])
    for a in sorted(sizes):
        try:
            ins = t.decode_at(image, t.discover(image, sizes, a))
        except Exception:
            continue
        for i in ins:
            if i.mnemonic:
                name = i.mnemonic.split()[0]
                counts[name][title] += 1
                key = (name, i.mnemonic)
                if name not in instances:
                    instances[name] = (title, a, i.mnemonic, i.code)
    done, order = set(), []
    for a in sorted(sizes):
        if a in done:
            continue
        try:
            t.translate_tree(image, sizes, a, done, order, False, libs)
        except (t.Unsupported, struct.error):
            pass
    good = {a for a, _ in order}
    for a in sorted(sizes):
        if a in good:
            continue
        own = set()
        try:
            addrs = t.discover(image, sizes, a)
        except Exception as e:
            own.add('discover: ' + re.sub(r'[0-9A-F]{8}', 'X', str(e))[:60])
            addrs = []
        for x in addrs:
            try:
                t.Instruction(x, t.word_at(image, t.IMAGE_BASE, x))
            except t.Unsupported as e:
                m = str(e)
                mm = re.match(r'vector opcode (\d+) word ([0-9A-F]+)', m)
                if mm:
                    w = int(mm.group(2), 16) | (int(mm.group(1)) << 26)
                    m = f'vecword op{w >> 26} x11={w & 0x7FF:03X} x6={w & 0x3F:02X}'
                elif m.startswith('r1 saved'):
                    m = 'setjmp/longjmp'
                own.add(m)
            except Exception as e:
                own.add('other ' + type(e).__name__)
        if not own:
            own.add('only callees / tree')
        for m in own:
            reasons[title][m] += 1
            examples[title].setdefault(m, f'{a:08X}')

ref = {}
for title, gen in (('crackdown', 'F:/Crackdown/crackdown-xbox360-recompiled/generated/default'),
                   ('mirrorsedge', 'F:/Mirrorsedge/MirrorsEdgeRewrite/generated/default')):
    wanted = set(instances)
    for f in sorted(Path(gen).glob('*_recomp.*.cpp')):
        cur, body = None, []
        with open(f, encoding='utf-8', errors='replace') as fh:
            for line in fh:
                s = line.strip()
                if s.startswith('// '):
                    if cur and cur not in ref:
                        ref[cur] = body
                    txt = s[3:]
                    tok = txt.split()[0] if txt.split() else ''
                    cur, body = (tok if tok in wanted else None), []
                elif cur is not None:
                    if s.startswith('loc_') or s.startswith('}'):
                        if cur not in ref:
                            ref[cur] = body
                        cur = None
                    else:
                        body.append(s)

total = collections.Counter()
for name, c in counts.items():
    total[name] = c['mirrorsedge'] + c['crackdown']
with open(out, 'w', encoding='utf-8') as o:
    o.write('# vector mnemonics by static occurrences (ME + CD)\n')
    for name, n in total.most_common():
        title, a, text, code = instances[name]
        o.write(f'\n## {name} {n} (ME {counts[name]["mirrorsedge"]}, CD {counts[name]["crackdown"]}) e.g. {title} sub_{a:08X}: {text}\n')
        o.write('any360: ' + ' | '.join(code or []) + '\n')
        o.write('rexglue: ' + ' | '.join(ref.get(name, ['?'])) + '\n')
    for title in reasons:
        o.write(f'\n# non-strict reasons {title} ({sum(reasons[title].values())} functions)\n')
        for msg, n in reasons[title].most_common(40):
            o.write(f'{n:6} {msg}  e.g. {examples[title].get(msg, "")}\n')
print('ok', len(total))
