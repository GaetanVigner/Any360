import bisect
import collections
import json
import re
import struct
import sys

sys.path.insert(0, 'tools')
import ppc_translate as t  # noqa: E402
import ppc_model  # noqa: E402

BASE = t.IMAGE_BASE


def sections(im):
    pe = struct.unpack_from('<I', im, 0x3C)[0]
    n = struct.unpack_from('<H', im, pe + 6)[0]
    opt = struct.unpack_from('<H', im, pe + 20)[0]
    s = pe + 24 + opt
    out = {}
    for i in range(n):
        h = s + 40 * i
        name = im[h:h + 8].rstrip(b'\0').decode()
        vsize, va = struct.unpack_from('<II', im, h + 8)
        flags = struct.unpack_from('<I', im, h + 36)[0]
        out[name] = (va, vsize, flags)
    return out


def pdata(im):
    va, vsize, _ = sections(im)['.pdata']
    d = {}
    for i in range(vsize // 8):
        b, data = struct.unpack_from('>II', im, va + 8 * i)
        if b:
            d[b] = max(1, (data >> 8) & 0x3FFFFF) * 4
    return d


def regions(im):
    out = []
    for name, (va, vsize, flags) in sections(im).items():
        if not flags & 0x20000000:
            continue
        n = vsize // 4
        words = struct.unpack_from(f'>{n}I', im, va)
        start, null, inside = None, 0, False
        for i, w in enumerate(words):
            if w in (0, 0xFFFFFFFF):
                null += 1
                if inside and null >= 2:
                    out.append((BASE + va + 4 * start, BASE + va + 4 * (i - null + 1)))
                    inside = False
            else:
                if not inside:
                    start, inside = i, True
                null = 0
        if inside:
            out.append((BASE + va + 4 * start, BASE + va + vsize))
    return sorted(out)


def word(im, a):
    return struct.unpack_from('>I', im, a - BASE)[0]


def discover(im, entry, known, size, region):
    """ReXGlue's discoverBlocks: the addresses of the function's instructions and its labels."""
    end = entry + size if size else region[1]
    visited, starts, labels = set(), {entry}, set()
    work = collections.deque([entry])
    while work:
        b = work.popleft()
        if b in visited or not entry <= b < end:
            continue
        a = b
        while entry <= a < end:
            w = word(im, a)
            visited.add(a)
            op = w >> 26
            lk = w & 1
            stop = False
            internal = lambda x: entry <= x < end and (x == entry or x not in known)
            def push(x, label=True):
                if internal(x):
                    if label:
                        labels.add(x)
                    if x not in visited and x not in starts:
                        starts.add(x)
                        work.append(x)
            if op in (16, 18, 19) and not (op == 19 and (w >> 1) & 0x3FF not in (16, 528)):
                target = None
                if op == 18:
                    target = ((w & 0x3FFFFFC) - (0x4000000 if w & 0x2000000 else 0) + (0 if w & 2 else a)) & 0xFFFFFFFF
                elif op == 16:
                    target = (t.s14(w) + (0 if w & 2 else a)) & 0xFFFFFFFF
                conditional = (op == 16 and (w >> 21) & 0x14 != 0x14) or (op == 19 and (w >> 21) & 31 != 20)
                if lk:
                    pass
                elif w == 0x4E800020:
                    stop = True
                elif op == 19 and (w >> 1) & 0x3FF == 528 and conditional:
                    push(a + 4, False)
                elif op == 19 and (w >> 1) & 0x3FF == 528:
                    try:
                        table = t.jump_table(im, BASE, a, entry)
                    except t.Unsupported:
                        table = None
                    for x in (table[1] if table else ()):
                        if x != entry and x in known:
                            continue
                        if x >= end and x < region[1]:
                            end = x + 4
                        labels.add(x)
                        if x not in visited and x not in starts:
                            starts.add(x)
                            work.append(x)
                    stop = True
                elif conditional:
                    if target is not None:
                        push(target)
                    push(a + 4, False)
                else:
                    if target is not None and internal(target):
                        push(target)
                    stop = True
            if stop or w in (0, 0xFFFFFFFF):
                break
            a += 4
    labels &= visited
    return sorted(visited), labels


LABEL = re.compile(r'^loc_([0-9A-F]+):', re.M)
COUNT = re.compile(r'^[ \t]*// [a-z][a-z0-9_.]*[+-]?(?: [^\n]*)?\n(?![ \t]*//)', re.M)

if __name__ == '__main__':
    title = sys.argv[1]
    p = json.load(open(f'titles/{title}/pipeline.json'))
    im = open(p['image'], 'rb').read()
    rows = json.load(open(f'docs/data/functions-{title}.json', encoding='utf-8'))['rows']
    sizes = {int(r[0], 16): r[1] for r in rows}
    known = set(sizes)
    pd = pdata(im)
    rg = regions(im)
    rstarts = [r[0] for r in rg]
    found = ppc_model.functions(p['generated'])
    c = collections.Counter()
    bad = collections.defaultdict(list)
    for a in sorted(sizes):
        k = bisect.bisect_right(rstarts, a) - 1
        if k < 0 or not rg[k][0] <= a < rg[k][1]:
            c['no region'] += 1
            continue
        insns, labels = discover(im, a, known, pd.get(a, 0), rg[k])
        body = found.get(f'{a:08X}', '')
        ref_labels = {int(x, 16) for x in LABEL.findall(body)}
        contiguous = insns == list(range(a, a + 4 * len(insns), 4))
        kind = 'pdata' if a in pd else 'no pdata'
        words = len(re.findall(r'^	// [a-z]', body, re.M))
        key = (kind, 'count ok' if len(insns) == words else 'count differs',
               'labels ok' if labels == ref_labels else 'labels differ', 'contiguous' if contiguous else 'gaps')
        c[key] += 1
        if len(bad[key]) < 4 and key[1] != 'count ok':
            bad[key].append((hex(a), len(insns), words))
    for k, v in sorted(c.items(), key=lambda x: -x[1]):
        print(v, k, bad.get(k, ''))
