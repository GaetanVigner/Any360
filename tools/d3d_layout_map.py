#!/usr/bin/env python3
"""A title's D3D device layout (any360::xdk::D3dLayout) read from the evidence of its own D3D runtime.

    python tools/d3d_layout_map.py <title> [--reference crackdown] [--out titles/<title>/d3d_layout.json]

The reference title's layout is D3dLayout's defaults (layer/xdk/include/any360/xdk/d3d_state.h). Every function of the
reference's XDK D3D runtime (its modules.json range) whose mnemonic sequence is the same as exactly one function of
the title's D3D range is paired with it, and the two are read instruction by instruction:

  - a memory operand N(rX) whose N differs between the two gives the pair (reference N, title N): a device field
    that moved (the operands' registers must be the same in both);
  - an address built from lis + a 16-bit offset (addi, or N(rX) after lis) whose value differs gives the pair
    (reference address, title address): a constant of the runtime in the image.

For each field of the layout, the title's value is the one its reference value is paired with: kept when every
pairing that names it agrees (and the count of agreeing pairings is the evidence), reported as conflicting
otherwise, missing when no paired function reads it. Fields read by hand in the title's own code
(titles/<title>/d3d_layout_read.json: field -> value, the functions that read it, how) replace what the pairings
give: fields the reference's runtime does not have, or whose only pairing is another field's. device_bytes is a bound for the binders' plain-memory check, not a field: it keeps
the reference's value when every field the reference holds below it stays below it in the title (the ring's and the
segments' fields past it have their own extent). blend_extent is a bound too, the end of
the words the blend setters touch: the last of blend_control, blend_flags and target_blend, plus 4, once all are read
(the reference's 11576 is its blend_flags at 11572 plus 4). The value fields (VALUES: bits, roundings) are not offsets: never
paired, only read by hand. A field whose value equals its reference value in the paired
code (the operand is the same in both) counts as evidence for an unchanged field.

The dirty bits come from the title's flushes, not from pairings (read_flush): where each group of bits is.

Writes the title's layout as JSON: each field, its value, how many pairings back it and in which functions.
"""
import argparse
import difflib
import hashlib
import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_dirty  # noqa: E402  (the dirty groups)
import inventory  # noqa: E402  (a title's generated folders)
import shared_functions as sf  # noqa: E402

MEM = re.compile(r'^(\S+)\s+(.*)$')
DISP = re.compile(r'(-?\d+)\((r\d+)\)')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ADDI = re.compile(r'^addi (r\d+),(r\d+),(-?\d+)$')


def raw_bodies(title):
    """Each function's listing as generated (operands kept), cut after its last return."""
    generated = None
    for config in ('progress.json', 'pipeline.json'):
        path = ROOT / 'titles' / title / config
        if path.exists():
            generated = json.loads(path.read_text(encoding='utf-8')).get('generated')
            if generated:
                break
    bodies = {}
    for path in inventory.generated_files(generated, '*recomp*.cpp'):
        name, asm = None, []
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            m = sf.DEFINE.match(line)
            if m:
                if name:
                    bodies[name] = sf.cut(asm)
                name, asm = m.group(1) or m.group(2), []
                continue
            s = line.strip()
            if name and s.startswith('// ') and not s.startswith('// ---'):
                asm.append(s[3:])
        if name:
            bodies[name] = sf.cut(asm)
    return bodies


def d3d_range(title):
    mods = json.loads((ROOT / 'titles' / title / 'modules.json').read_text(encoding='utf-8'))['modules']
    return [(int(m['start'], 16), int(m['end'], 16)) for m in mods if m['name'] == 'XDK D3D runtime']


def in_ranges(name, ranges):
    a = int(name[4:], 16)
    return any(s <= a < e for s, e in ranges)


def mnemonics(asm):
    return [x.split()[0] if x.split() else x for x in asm]


def constants(asm):
    """Per instruction: the image address it forms from a lis earlier in the function (or None)."""
    high = {}
    out = []
    for ins in asm:
        value = None
        m = LIS.match(ins)
        if m:
            high[m.group(1)] = (int(m.group(2)) & 0xFFFF) << 16
        else:
            m = ADDI.match(ins)
            if m and m.group(2) in high:
                value = (high[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF
            else:
                d = DISP.search(ins)
                if d and d.group(2) in high:
                    value = (high[d.group(2)] + int(d.group(1))) & 0xFFFFFFFF
            mm = MEM.match(ins)
            if mm:  # a register written by this instruction loses its lis value
                dest = mm.group(2).split(',')[0]
                if dest in high and not ins.startswith(('st', 'cmp', 'b')):
                    del high[dest]
        out.append(value)
    return out


def pair_functions(ref, tit, min_ratio):
    """Each title function with the reference function whose mnemonics align best (ratio >= min_ratio), when that
    reference function picks it back (mutual best)."""
    rm = {n: mnemonics(a) for n, a in ref.items() if len(a) >= 6}
    tm = {n: mnemonics(a) for n, a in tit.items() if len(a) >= 6}
    def best(src, dst):
        out = {}
        for n, a in src.items():
            ca = Counter(a)
            top = []
            for m, b in dst.items():
                if not 0.8 <= len(b) / len(a) <= 1.25:
                    continue
                inter = sum((ca & Counter(b)).values())
                top.append((2 * inter / (len(a) + len(b)), m))
            top.sort(reverse=True)
            score, pick = 0.0, None
            for _, m in top[:4]:
                r = difflib.SequenceMatcher(None, a, dst[m], autojunk=False).ratio()
                if r > score:
                    score, pick = r, m
            if pick and score >= min_ratio:
                out[n] = pick
        return out
    fwd, back = best(rm, tm), best(tm, rm)
    return [(r, t) for r, t in fwd.items() if back.get(t) == r]


def layout_defaults():
    """D3dLayout's fields and their defaults, read from its declaration."""
    text = (ROOT / 'layer/xdk/include/any360/xdk/d3d_state.h').read_text(encoding='utf-8')
    body = text[text.index('struct D3dLayout {'):]
    body = body[:body.index('\n};')]
    fields = {}
    for line in body.splitlines():
        line = line.split('//')[0].strip()
        if not line.startswith('uint32_t'):
            continue
        for decl in re.findall(r'(\w+)(\[\d+\])?\s*=\s*(\{[^}]*\}|[0-9xXa-fA-Fu* ]+)', line[len('uint32_t'):]):
            name, array, value = decl
            if array:
                vals = [eval(v.strip().rstrip('uU')) for v in value.strip('{} ').split(',')]
                for i, v in enumerate(vals):
                    fields[f'{name}[{i}]'] = v
            else:
                fields[name] = eval(value.strip().replace('u', '').replace('U', ''))
    return fields


# The layout's values (bits, roundings), not offsets: never paired, only read by hand.
VALUES = {'direct_scratch_mask', 'no_segment_mask', 'top_round_mask', 'segment_tag_mask'}
# The binders' frames (values): read from the title's own SetTexture and SetStreamSource (read_binders), never paired.
FRAMES = {'texture_record', 'stream_record', 'stream_offset'}
# Which runtime the layout is: written by d3d_layout_header.py.
HEADER = {'variant'}


BINDERS = {'D3DDevice_SetTexture': 'sub_826AF038', 'D3DDevice_SetStreamSource': 'sub_826B1D30'}  # in the reference


def read_binders(fields, title, bodies, pairs, out, unknown):
    """Where the binders keep the release record below their caller's r1 (the frame's size less the record's offset in
    it), and whether SetStreamSource reads its offset (r6): from the functions of those names (d3d_names.json), else
    those paired with the reference's."""
    names_path = ROOT / 'titles' / title / 'd3d_names.json'
    names = json.loads(names_path.read_text(encoding='utf-8')) if names_path.exists() else {}
    paired = dict(pairs)

    def put(f, value, evidence, name):
        if value is None:
            unknown.append(f)
        else:
            out[f] = {'value': value, 'evidence': evidence, 'functions': [name], 'reference': fields[f]}

    for name, reference in BINDERS.items():
        at = [f'sub_{a[2:].upper()}' for a, v in names.items() if a.startswith('0x') and v[0] == name]
        function = next((f for f in at + [paired.get(reference)] if f in bodies), None)
        asm = bodies.get(function, [])
        frame = next((int(m.group(1)) for m in (re.match(r'stwu r1,-(\d+)\(r1\)', x) for x in asm) if m), None)
        record = None
        for x, y in zip(asm, asm[1:]):
            load, store = re.match(r'ld (r\d+),(\d+)\(r1\)', x), re.match(r'std (r\d+),0\(r3\)', y)
            if load and store and load.group(1) == store.group(1):
                record = int(load.group(2))
        below = frame - record if frame and record is not None else None
        field = 'texture_record' if name.endswith('Texture') else 'stream_record'
        put(field, below, f'its frame is {frame} bytes, its release record at {record}(r1)', function)
        if field == 'stream_record':
            put('stream_offset', None if below is None else int(reads_before_write(asm, 'r6')),
                'whether it reads r6 (the offset in the buffer) before writing it', function)


def reads_before_write(asm, register):
    """Whether the function reads `register` as it came."""
    for ins in asm:
        name, _, rest = ins.partition(' ')
        ops = [o.strip() for o in rest.split(',')]
        reads = ops if name.startswith(('st', 'cmp', 'rlwimi', 'rldimi', 'tw', 'td', 'mt')) else ops[1:]
        if any(re.search(rf'\b{register}\b', o) for o in reads):
            return True
        if ops[0] == register:
            return False
    return False


def read_flush(fields, bodies, out, unknown):
    """The dirty words as the title's flushes read them (d3d_dirty.groups): each group's word and top bit, the float
    constants' dirty words and first registers, and the reference's three words where the title keeps none of its
    float words there. The flush decides: a pairing that says otherwise is replaced, or dropped to unknown."""
    found, floats, where = d3d_dirty.groups(bodies)

    def put(f, value, evidence, functions):
        if f in unknown:
            unknown.remove(f)
        out[f] = {'value': value, 'evidence': evidence, 'functions': sorted(functions)[:4], 'reference': fields[f]}

    def drop(f):
        out.pop(f, None)
        if f not in unknown:
            unknown.append(f)

    for i, (name, _, _, width, _) in enumerate(d3d_dirty.GROUPS):
        for f, v in zip((f'dirty_word[{i}]', f'dirty_top[{i}]'), found.get(name, ())):
            put(f, v, f'the {name} group ({width} bits) as {len(set(where[name]))} flushes read it', set(where[name]))
        if name not in found:
            drop(f'dirty_word[{i}]')
            drop(f'dirty_top[{i}]')
    if not where:
        return
    flushes = {n for names in where.values() for n in names}
    for i, upload in enumerate(d3d_dirty.FLOAT_UPLOADS):
        if upload not in floats:
            continue
        word, source = floats[upload]
        for f, v in ((f'float_dirty[{i}]', word), (f'float_constant_base[{i}]', source // 16)):
            if f not in out or out[f]['value'] != v:
                put(f, v, 'as the flushes read it', flushes)
    words = {word for word, _ in floats.values()}
    group_words = {word for word, _ in found.values()}
    for f in ('state_dirty', 'fetch_dirty', 'constant_dirty', 'state_busy'):
        v = out.get(f, {}).get('value')
        read = v is None or 2 * sum(any(re.match(rf'ld r\d+,{v}\(', x) for x in bodies[n]) for n in flushes) >= len(flushes)
        if v is not None and (v in words or not read or (f == 'state_busy' and v in group_words)):
            drop(f)




def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('title')
    ap.add_argument('--reference', default='crackdown')
    ap.add_argument('--out')
    ap.add_argument('--min-ratio', type=float, default=0.85)
    ap.add_argument('--range', help='START-END (hex): the D3D range of the title when it has no modules.json yet')
    args = ap.parse_args()
    ref_all, tit_all = raw_bodies(args.reference), raw_bodies(args.title)
    ref = {n: a for n, a in ref_all.items() if in_ranges(n, d3d_range(args.reference))}
    title_range = ([tuple(int(x, 16) for x in args.range.split('-'))] if args.range else d3d_range(args.title))
    tit = {n: a for n, a in tit_all.items() if in_ranges(n, title_range)}
    pairs = pair_functions(ref, tit, args.min_ratio)
    disp = defaultdict(Counter)    # reference offset -> title offsets
    image = defaultdict(Counter)   # reference address -> title addresses
    where = defaultdict(set)
    for rn, tn in pairs:
        ra, ta = ref[rn], tit[tn]
        rc, tc = constants(ra), constants(ta)
        sm = difflib.SequenceMatcher(None, mnemonics(ra), mnemonics(ta), autojunk=False)
        for tag, i1, i2, j1, j2 in sm.get_opcodes():
            if tag != 'equal':
                continue
            for i, j in zip(range(i1, i2), range(j1, j2)):
                x, y = ra[i], ta[j]
                if rc[i] is not None and tc[j] is not None:
                    image[rc[i]][tc[j]] += 1
                    where[('image', rc[i], tc[j])].add(tn)
                    continue
                dx, dy = DISP.findall(x), DISP.findall(y)
                if len(dx) == len(dy):
                    for (ox, rx), (oy, ry) in zip(dx, dy):
                        if rx != 'r1' and ry != 'r1':
                            disp[int(ox)][int(oy)] += 1
                            where[('disp', int(ox), int(oy))].add(tn)
    fields = layout_defaults()
    # The device's offsets move by segments: per reference offset, the shift most of its pairings give (two at least,
    # three quarters of them); a field between two such offsets with the same shift takes that shift. Only offsets past
    # the device's first 1 KB are inferred so: below it the layout also holds register indexes and other objects'
    # offsets (float_constant_base, the query's fields), which only direct pairings decide. A pairing that disagrees
    # with its segment counts only with three pairings or more.
    shifts = []
    for o in sorted(disp):
        c = disp[o]
        value, n = c.most_common(1)[0]
        if o >= 0 and n >= 2 and n >= 0.75 * sum(c.values()):
            shifts.append((o, value - o, n))

    def segment(v):
        below = [s for s in shifts if s[0] <= v]
        above = [s for s in shifts if s[0] >= v]
        if below and above and below[-1][1] == above[0][1]:
            return below[-1][1], below[-1][0], above[0][0]
        return None

    out, unknown = {}, []
    for f, v in fields.items():
        if f in VALUES:
            unknown.append(f)
            continue
        if f in FRAMES or f in HEADER or f.startswith(('dirty_word[', 'dirty_top[')):
            continue
        kind = 'image' if v >= 0x80000000 else 'disp'
        c = (image if kind == 'image' else disp).get(v, Counter())
        seg = segment(v) if kind == 'disp' else None
        entry = None
        if c:
            value, n = c.most_common(1)[0]
            if c[v] == n:
                value = v
            agrees = value == v or (seg is not None and value == v + seg[0])
            against = seg is not None and not agrees and n < 3
            if ((n >= 2 and n >= 0.6 * sum(c.values())) or agrees) and not against:
                entry = {'value': value, 'evidence': f'{n} of {sum(c.values())} pairings',
                         'functions': sorted(where[(kind, v, value)])[:4]}
        if entry is None and seg is not None and v >= 1024:
            entry = {'value': v + seg[0], 'evidence': f'segment {seg[0]:+d} (fields {seg[1]} and {seg[2]} of the reference)'}
        if entry is None:
            unknown.append(f)
            continue
        entry['reference'] = v
        out[f] = entry
    bound = fields.get('device_bytes')
    if bound is not None and 'device_bytes' in unknown:
        read = [(d['value'], f) for f, d in out.items() if d['reference'] < bound and d['value'] < 0x80000000]
        if read and max(read)[0] < bound:
            unknown.remove('device_bytes')
            out['device_bytes'] = {'value': bound, 'reference': bound,
                                   'evidence': f'a bound, not a field: every device field read here lies below it '
                                               f'(the last, {max(read)[1]}, at {max(read)[0]})'}
    read_flush(fields, tit_all, out, unknown)
    read_binders(fields, args.title, tit_all, pairs, out, unknown)
    read_path = ROOT / 'titles' / args.title / 'd3d_layout_read.json'
    if read_path.exists():
        for f, d in json.loads(read_path.read_text(encoding='utf-8'))['fields'].items():
            if f not in fields:
                sys.exit(f'{read_path}: {f} is not a field of D3dLayout')
            out[f] = {'value': d['value'], 'evidence': "read in the title's code: " + d['evidence'],
                      'functions': d['functions'], 'reference': fields[f]}
            if f in unknown:
                unknown.remove(f)
    blend = ['blend_control', 'blend_flags'] + [f'target_blend[{i}]' for i in range(4)]
    if 'blend_extent' in unknown and all(f in out for f in blend):
        last = max(blend, key=lambda f: out[f]['value'])
        unknown.remove('blend_extent')
        out['blend_extent'] = {'value': out[last]['value'] + 4, 'reference': fields['blend_extent'],
                               'evidence': f'a bound, not a field: the end of the words the blend setters touch '
                                           f'(the last, {last}, at {out[last]["value"]})'}
    print(f'{len(pairs)} functions paired ({len(ref)} in the D3D range of {args.reference}, {len(tit)} in that of {args.title})')
    print('segments (reference offset: shift, pairings): ' + ' '.join(f'{o}:{s:+d}({n})' for o, s, n in shifts))
    print(f'{len(out)} of {len(fields)} fields read, unknown: {unknown}')
    for f, d in out.items():
        mark = '' if d['value'] == d['reference'] else ' MOVED'
        print(f"  {f}: {d['reference']} -> {d['value']}{mark}  [{d['evidence']}]")
    if args.out:
        Path(args.out).write_text(json.dumps({'_comment': f'D3dLayout of {args.title} (any360::xdk::D3dLayout), read by '
                                                          f'tools/d3d_layout_map.py from the functions of its D3D runtime '
                                                          f'paired with those of {args.reference} (whose values are the '
                                                          f'defaults). unknown: no evidence; the natives that read those '
                                                          f'fields are not bound in this title.',
                                              'reference': args.reference, 'fields': out, 'unknown': unknown,
                                              'unknown_reference': {f: fields[f] for f in unknown}},
                                             indent=1) + '\n', encoding='utf-8')
    return 0


if __name__ == '__main__':
    sys.exit(main())
