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

For each field of the layout, the title's value is the one its reference value is paired with, kept only when every
pairing that names it agrees (and the count of agreeing pairings is the evidence). A value most pairings give but not
all, or one inferred from the shift of the offsets around it, is written only when a second reading gives the same:
the paired functions whose instructions are the same one by one (exact_readings), all agreeing (two functions at
least when nothing else gives the value). A second reading that contradicts a unanimous pairing makes the field unknown. The fetch constants'
base has readings of its own (read_fetch). What stays inferred is unknown, with the value and why under
"unconfirmed". Fields read by hand in the title's own code
(titles/<title>/d3d_layout_read.json: field -> value, the functions that read it, how) replace what the pairings
give: fields the reference's runtime does not have, or whose only pairing is another field's. device_bytes is a bound for the binders' plain-memory check, not a field: it keeps
the reference's value when every field the reference holds below it stays below it in the title (the ring's and the
segments' fields past it have their own extent). blend_extent is a bound too, the end of
the words the blend setters touch: the last of blend_control, blend_flags and target_blend, plus 4, once all are read
(the reference's 11576 is its blend_flags at 11572 plus 4). The value fields (VALUES: bits, roundings) are not offsets: never
paired, only read by hand. A field whose value equals its reference value in the paired
code (the operand is the same in both) counts as evidence for an unchanged field.

A field whose place one function settles alone (read_reserve: the command buffer's cursor and limit in RingAlloc, found by
its instructions, not its name) is that function's, whatever the pairings say; those that say otherwise are printed.

The dirty bits come from the title's flushes, not from pairings (read_flush): where each group of bits is.
The bool constants' block, the pending query's bytes and the draws' flag bit come from the draws too (d3d_draw_fields), the tiles'
interpolation and the alpha controls from the shader flush (d3d_flush_shaders).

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
import d3d_draw_fields  # noqa: E402  (what the draws read)
import d3d_flag_bits  # noqa: E402
import d3d_flush_shaders  # noqa: E402  (what the shader flush reads)
import d3d_layout_code  # noqa: E402
import inventory  # noqa: E402  (a title's generated folders)
import shared_functions as sf  # noqa: E402

MEM = re.compile(r'^(\S+)\s+(.*)$')
DISP = re.compile(r'(-?\d+)\((r\d+)\)')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ADDI = re.compile(r'^addi (r\d+),(r\d+),(-?\d+)$')


def layout_file(title):
    return ROOT / 'titles' / title / 'd3d_layout.json'


def generated_of(title, folder=None):
    """The title's generated folders; the one named `folder` alone, when its layout is that module's."""
    generated = None
    for config in ('progress.json', 'pipeline.json'):
        path = ROOT / 'titles' / title / config
        if path.exists():
            generated = json.loads(path.read_text(encoding='utf-8')).get('generated')
            if generated:
                break
    if folder:
        generated = [g for g in inventory.generated_dirs(generated) if g.name == folder]
        if not generated:
            sys.exit(f'{title}: no generated folder named {folder}')
    return generated


def raw_bodies(title, folder=None):
    """Each function's listing as generated (operands kept), cut after its last return."""
    bodies = {}
    for path in inventory.generated_files(generated_of(title, folder), '*recomp*.cpp'):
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


# The layout's values (bits, roundings), not offsets: never paired; the flag bytes' bits read by d3d_flag_bits, the
# others by hand.
BITS = d3d_flag_bits.FIELDS + ('shader_flag_mask',)
VALUES = {'top_round_mask', 'segment_tag_mask', *BITS}
# The binders' frames (values): read from the title's own SetTexture and SetStreamSource (read_binders), never paired.
FRAMES = {'texture_record', 'stream_record', 'stream_offset'}
# Which runtime the layout is: written by d3d_layout_header.py.
HEADER = {'variant'}


def device_operands(asm):
    """Per instruction: (its operand's offset, with the base register's own, from the device r3 comes with) or None:
    a load or store N(rX), or an address addi forms."""
    held, out = {'r3': 0}, []
    for i, ins in enumerate(asm):
        name, _, rest = ins.partition(' ')
        ops = [o.strip() for o in rest.split(',')]
        d = DISP.search(ins)
        at = add = None
        if d and d.group(2) in held:
            at = held[d.group(2)] + int(d.group(1))
        m = ADDI.match(ins)
        if m and m.group(2) in held:
            at = add = held[m.group(2)] + int(m.group(3))
        elif name == 'mr' and ops[-1] in held:
            add = held[ops[-1]]
        out.append(at)
        if name in ('bl', 'bctrl') and i != 1:  # the second instruction's call saves the registers
            for r in [r for r in held if int(r[1:]) < 13]:
                del held[r]
        elif not name.startswith(('st', 'cmp', 'b', 'tw', 'td', 'mt', 'dc')) and re.fullmatch(r'r\d+', ops[0]):
            held.pop(ops[0], None)
            if add is not None:
                held[ops[0]] = add
    return out


def names_of(title):
    path = ROOT / 'titles' / title / 'd3d_names.json'
    data = json.loads(path.read_text(encoding='utf-8')) if path.exists() else {}
    return {f'sub_{a[2:].upper()}': v[0] for a, v in data.items() if a.startswith('0x')}


def known_pairs(reference, title, ref, tit):
    """The functions db/xdk.json names in both titles (read or found by their bodies, whatever the mnemonics say of
    their twins: the setters of one word differ by a shift alone)."""
    path = ROOT / 'db' / 'xdk.json'
    out = []
    for entry in json.loads(path.read_text(encoding='utf-8')) if path.exists() else []:
        at = [f"sub_{entry['titles'].get(t, '0x')[2:].upper()}" for t in (reference, title)]
        if entry.get('library') == 'D3D' and at[0] in ref and at[1] in tit:
            out.append((at[0], at[1], entry['name']))
    return out


# The words of the fields longer than one: an operand inside a field (its second word, a byte of it) reads the field.
SPANS = {'wrapping': 16}


def inside(readings, start, span, starts):
    """{the field's title offset: functions} from the readings of the bytes inside it that no other field starts at."""
    out = defaultdict(set)
    for x in range(start, start + span):
        if x == start or x not in starts:
            for y, functions in readings.get(x, {}).items():
                out[y - (x - start)] |= functions
    return out


def scaled(asm):
    """Per instruction: the offset an indexed address starts at, when it adds a constant to an index then scales it
    (addi rX,index,2496 ; ... ; rlwinm rY,rX,2,0,29: 9984; mulli too), or None."""
    out = []
    for i, ins in enumerate(asm):
        m, value = ADDI.match(ins), None
        if m and m.group(2) != 'r1' and int(m.group(3)) > 0:
            for later in asm[i + 1:i + 7]:
                s = re.match(rf'rlwinm r\d+,{m.group(1)},(\d+),0,(\d+)$', later)
                if s and int(s.group(1)) + int(s.group(2)) == 31 and int(s.group(1)):
                    value = int(m.group(3)) << int(s.group(1))
                s = re.match(rf'mulli r\d+,{m.group(1)},(\d+)$', later)
                if s:
                    value = int(m.group(3)) * int(s.group(1))
                if value is not None or re.match(rf'\S+ {m.group(1)},', later):
                    break
        out.append(value)
    return out


def ranked_readings(ref, tit, pairs, device_functions):
    """{reference offset: {title offset: functions}} from the paired functions that take the device, each one's
    offsets of the device as a set: the same number in both, the lowest with the lowest and so on, whatever the order
    the instructions read them in."""
    out = defaultdict(lambda: defaultdict(set))
    for rn, tn in pairs:
        if rn not in device_functions:
            continue
        a, b = (sorted({x for x in device_operands(asm) if x}) for asm in (ref[rn], tit[tn]))
        if len(a) == len(b):
            for x, y in zip(a, b):
                out[x][y].add(tn)
    return out


def exact_readings(ref, tit, pairs, device_functions):
    """{reference offset: {title offset: functions}} from the paired functions whose instructions are the same one by
    one, so that no operand is compared with another's: every load and store of the same base register, and the
    addresses addi forms from r3's object. Where the functions that take the device (device_functions, by the
    reference's names) read an offset from it, theirs alone: another object's field at the same offset says nothing."""
    every, own = defaultdict(lambda: defaultdict(set)), defaultdict(lambda: defaultdict(set))
    for rn, tn in pairs:
        ra, ta = ref[rn], tit[tn]
        if mnemonics(ra) != mnemonics(ta):
            continue
        rows = zip(ra, ta, constants(ra), constants(ta), device_operands(ra), device_operands(ta),
                   scaled(ra), scaled(ta))
        for x, y, xc, yc, xd, yd, xs, ys in rows:
            dx, dy = DISP.search(x), DISP.search(y)
            if xc is not None and yc is not None:
                every[xc][yc].add(tn)
                continue
            if dx and dy:
                if dx.group(2) == dy.group(2) != 'r1':
                    every[int(dx.group(1))][int(dy.group(1))].add(tn)
            elif xs is not None and ys is not None:
                every[xs][ys].add(tn)
            elif xd is not None and yd is not None:
                every[xd][yd].add(tn)
            if rn in device_functions and xd is not None and yd is not None:
                own[xd][yd].add(tn)
    return {**every, **own}


def read_fetch(tit):
    """The fetch constants' base, two ways: the flush that sends them (the address of its FETCH_UPLOAD), and the
    sampler state getters (a word at 24 * stage + K from the device, the words 1, 3, 4 and 5 of six; or the stage
    + S, times 24). {how: {base: functions}}."""
    out = defaultdict(lambda: defaultdict(set))
    getters = defaultdict(set)
    for name, asm in tit.items():
        text = ' ; '.join(asm)
        if re.search(r'li r\d+,18432 ;', text) and re.search(r'mulli r\d+,r\d+,24 ;', text) and re.search(
                r'mulli r\d+,r\d+,6 ;', text):
            formed = {at for x, at in zip(asm, device_operands(asm))
                      if ADDI.match(x) and at and at == int(ADDI.match(x).group(3)) >= 1000}
            if len(formed) == 1:
                out['the flush that sends them'][formed.pop()].add(name)
        m = re.search(r'mulli (r\d+),r4,24 ; add (r\d+),(r\d+),(r\d+) ; l(?:wz|bz|hz) r\d+,(\d+)\((r\d+)\)', text)
        if m and len(asm) < 24 and m.group(2) == m.group(6) and {m.group(3), m.group(4)} == {m.group(1), 'r3'}:
            getters[int(m.group(5))].add(name)
        m = re.search(r'addi (r\d+),r4,(\d+) ;(?: [^;]+ ;){0,3} mulli (r\d+),\1,24', text)
        if m:
            out['the stage plus a constant, times 24'][24 * int(m.group(2))].add(name)
    if len(getters) >= 4 and max(getters) - min(getters) <= 20:
        base = max(getters) - 20
        if {k - base for k in getters} <= {0, 4, 12, 16, 20}:
            out['the sampler state getters'][base] = set().union(*getters.values())
    return out


# Stream 0's fetch constant from the first of the 18 (the setter indexes them by 17 - stream, times 8).
STREAM_ZERO = 17 * 8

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


def read_shader_flag(fields, title, bodies, pairs, out, unknown):
    """The byte whose bit says that the vertex shader is linked, from the title's SetVertexShader: the one it loads from
    the device and stores back with one bit cleared. The reference keeps it beside the query's flags; a runtime that
    moved the bit into the next byte does not."""
    names = [f for f, n in names_of(title).items() if n == 'D3DDevice_SetVertexShader']
    bits = set()
    function = next((f for f in names + [dict(pairs).get('sub_826B3848')] if f in bodies), None)
    asm, at = bodies.get(function, []), set()
    operands = device_operands(asm)
    for i, ins in enumerate(asm):
        load = re.match(r'lbz (r\d+),', ins)
        if not load or operands[i] is None:
            continue
        r = load.group(1)
        for j in range(i + 1, min(i + 10, len(asm))):
            cleared = re.match(rf'(rlwinm {r},{r},0,0,30|clrlwi {r},{r},25)$', asm[j])
            if cleared and any(
                    re.match(rf'stb {r},', asm[k]) and operands[k] == operands[i] for k in range(j, min(j + 6, len(asm)))):
                at.add(operands[i])
                bits.add(1 if cleared.group(1).startswith('rlwinm') else 0x80)
    if len(at) == 1:
        out['shader_flags'] = {'value': at.pop(), 'evidence': 'the byte SetVertexShader clears one bit of',
                               'functions': [function], 'reference': fields['shader_flags']}
        if len(bits) == 1:
            out['shader_flag_mask'] = {'value': bits.pop(), 'evidence': 'the bit SetVertexShader clears',
                                       'functions': [function], 'reference': fields['shader_flag_mask']}
            unknown.remove('shader_flag_mask')
    else:
        unknown.append('shader_flags')


# RingAlloc: the cursor plus 4 * r4 against the limit; past it a kick and the same test again; the cursor handed back.
RESERVE = re.compile(
    r'ble (?:cr\d,)?0x\w+ ; bl 0x\w+ ; '
    r'lwz (?P<at>r\d+),(?P<cursor>\d+)\((?P<device>r\d+)\) ; lwz (?P<end>r\d+),(?P<limit>\d+)\((?P=device)\) ; '
    r'add (?P<sum>r\d+),(?:(?P<bytes>r\d+),(?P=at)|(?P=at),(?P<bytes2>r\d+)) ; cmplw (?:cr\d,)?(?P=sum),(?P=end) ; '
    r'ble (?:cr\d,)?0x\w+ ;.* lwz r3,(?P=cursor)\((?P=device)\)')


def read_reserve(bodies):
    """{(cursor, limit): functions}: the device's offsets RingAlloc tests, from the functions of its shape: the room for
    the second argument's dwords tested, made, tested again at the same two offsets, and the cursor handed back."""
    found = defaultdict(set)
    for name, asm in bodies.items():
        m = RESERVE.search(' ; '.join(asm)) if 16 <= len(asm) <= 48 else None
        if not m or f"mr {m.group('device')},r3" not in asm:
            continue
        size = re.compile(r'rlwinm %s,(r\d+),2,0,29' % (m.group('bytes') or m.group('bytes2')))
        dwords = {s.group(1) for s in map(size.fullmatch, asm) if s}
        first = asm[:next(i for i, ins in enumerate(asm) if ins.startswith('ble '))]
        tested = all(any(re.fullmatch(r'lwz r\d+,%s\((?:r3|%s)\)' % (m.group(k), m.group('device')), ins) for ins in first)
                     for k in ('cursor', 'limit'))
        if tested and any(d == 'r4' or f'mr {d},r4' in asm for d in dwords):
            found[int(m.group('cursor')), int(m.group('limit'))].add(name)
    return found


def put_reserve(fields, bodies, out, unknown, unconfirmed, disp, where):
    """command_cursor and command_limit as RingAlloc has them, over the pairings' votes; the votes that say otherwise
    printed with their functions. Functions of its shape that differ settle nothing."""
    found = read_reserve(bodies)
    if len(found) != 1:
        if found:
            print(f'RingAlloc: {len(found)} readings, none taken: '
                  + '; '.join(f'{c}, {l} in {", ".join(sorted(n))}' for (c, l), n in sorted(found.items())))
        return
    (values, functions), = found.items()
    for f, value in zip(('command_cursor', 'command_limit'), values):
        others = {v: sorted(where[('disp', fields[f], v)]) for v in disp.get(fields[f], ()) if v != value}
        if others:
            print(f'{f}: {value} in RingAlloc ({", ".join(sorted(functions))}), over the pairings that give '
                  + '; '.join(f'{v} in {", ".join(n)}' for v, n in sorted(others.items())))
        out[f] = {'value': value, 'evidence': 'the word RingAlloc ' + (
                      'takes the room from and hands back' if f == 'command_cursor' else 'tests the room against'),
                  'functions': sorted(functions)[:4], 'reference': fields[f]}
        unconfirmed.pop(f, None)
        if f in unknown:
            unknown.remove(f)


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
    for f in ('state_dirty', 'fetch_dirty', 'constant_dirty'):  # the word of every group the reference keeps there
        names = [name for name, word, *_ in d3d_dirty.GROUPS if word == fields[f]]
        at = {found[name][0] for name in names if name in found}
        if len(at) == 1 and len(names) == sum(name in found for name in names) and f not in out:
            put(f, at.pop(), f"the word of the {', '.join(names)} groups in the flushes", flushes)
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
    ap.add_argument('--folder', help="for a title of several code modules, the generated folder (its name) of the one "
                                     "whose D3D runtime this is; kept in the layout, the default the next time")
    args = ap.parse_args()
    if not args.folder and layout_file(args.title).exists():
        args.folder = json.loads(layout_file(args.title).read_text(encoding='utf-8')).get('folder')
    ref_all, tit_all = raw_bodies(args.reference), raw_bodies(args.title, args.folder)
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
        rs, ts = scaled(ra), scaled(ta)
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
                if rs[i] is not None and ts[j] is not None:
                    disp[rs[i]][ts[j]] += 1
                    where[('disp', rs[i], ts[j])].add(tn)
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

    device_functions = {f for f, n in names_of(args.reference).items() if n.startswith('D3DDevice_') and 'Create' not in n}
    known = known_pairs(args.reference, args.title, ref_all, tit_all)
    device_functions |= {r for r, _, n in known if n.startswith('D3DDevice_') and 'Create' not in n}
    both = sorted(set(pairs) | {(r, t) for r, t, _ in known})
    exact = exact_readings(ref_all, tit_all, both, device_functions)
    ranked = ranked_readings(ref_all, tit_all, both, device_functions)
    starts = set(fields.values())
    fetch = read_fetch(tit)
    out, unknown, unconfirmed = {}, [], {}
    for f, v in fields.items():
        if f in VALUES:
            unknown.append(f)
            continue
        if f in FRAMES or f in HEADER or f == 'shader_flags' or f.startswith(('dirty_word[', 'dirty_top[')):
            continue
        kind = 'image' if v >= 0x80000000 else 'disp'
        c = (image if kind == 'image' else disp).get(v, Counter())
        seg = segment(v) if kind == 'disp' else None
        base = STREAM_ZERO if f == 'vertex_fetch_last' else 0
        v -= base
        c = (image if kind == 'image' else disp).get(v, Counter())
        second = exact.get(v, {})
        if kind == 'disp' and v >= 1024 and f != 'vertex_fetch_last':
            second = inside(exact, v, SPANS.get(f, 4), starts)
        how, alone = 'functions of the same instructions', True
        if len(second) != 1 and len(ranked.get(v, {})) == 1:
            alone = False
            second, how = ranked[v], "device functions, each one's offsets as a set"
        functions = set().union(*second.values()) if second else set()
        confirmed = next(iter(second)) if len(second) == 1 else None
        entry = why = None
        if f == 'fetch_constants':
            readings = {base for how in fetch.values() for base in how}
            if len(readings) == 1 and len(fetch) >= 2:
                entry = {'value': readings.pop(), 'evidence': 'read ' + str(len(fetch)) + ' ways: ' + ', '.join(sorted(fetch)),
                         'functions': sorted(set().union(*(n for how in fetch.values() for n in how.values())))[:4]}
            else:
                why = (None, 'readings: ' + '; '.join(f'{how}: {sorted(b)}' for how, b in sorted(fetch.items())))
        elif c:
            value, n = c.most_common(1)[0]
            if c[v] == n:
                value = v
            total = sum(c.values())
            agrees = value == v or (seg is not None and value == v + seg[0])
            against = seg is not None and not agrees and n < 3
            if n == total and (n >= 2 or agrees) and not against:
                if len(second) == 1 and next(iter(second)) != value or len(second) > 1 and value not in second:
                    why = (value, f'{n} of {total} pairings, but {sorted(second)} in the functions of the same instructions')
                else:
                    entry = {'value': value, 'evidence': f'{n} of {total} pairings',
                             'functions': sorted(where[(kind, v, value)])[:4]}
            elif (n >= 2 and n >= 0.6 * total or agrees) and not against:
                why = (value, f'{n} of {total} pairings')
        if entry is None and why is None and seg is not None and v >= 1024:
            why = (v + seg[0], f'segment {seg[0]:+d} (fields {seg[1]} and {seg[2]} of the reference)')
        if entry is None and confirmed is not None and f != 'fetch_constants' and (why[0] == confirmed if why else alone and len(functions) >= 2):
            entry = {'value': confirmed, 'evidence': f'{len(functions)} {how}, all agreeing'
                                                     + (f' ({why[1]})' if why else ''), 'functions': sorted(functions)[:4]}
        if entry is None:
            unknown.append(f)
            if why:
                unconfirmed[f] = {'value': None if why[0] is None else why[0] + base, 'evidence': why[1]}
            continue
        entry['value'] += base
        entry['reference'] = v + base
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
    put_reserve(fields, tit if read_reserve(tit) else tit_all, out, unknown, unconfirmed, disp, where)
    read_shader_flag(fields, args.title, tit_all, pairs, out, unknown)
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
    values = {f: d['value'] for f, d in out.items()}
    draws = d3d_draw_fields.read(tit, values, tit_all)
    bits = d3d_flag_bits.read(tit, {**{f: v[0] for f, v in draws.items()}, **values}, tit_all)
    apart = [f for f in bits if f in draws and bits[f][0] != draws[f][0]]
    if apart:
        sys.exit(f'{args.title}: {apart[0]} is {bits[apart[0]][0]} ({bits[apart[0]][1]}) but {draws[apart[0]][0]} in the draws')
    own = {**draws, **bits}
    own.update(d3d_flush_shaders.read(tit, {**{f: v[0] for f, v in own.items()}, **values}))
    for f, (value, evidence, functions) in own.items():
        if f in out and out[f]['value'] != value:
            sys.exit(f"{args.title}: {f} is {out[f]['value']} ({out[f]['evidence']}) but {value} in {', '.join(functions)}")
        if f not in out:
            out[f] = {'value': value, 'evidence': evidence, 'functions': functions, 'reference': fields[f]}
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
    for f in unknown:
        if f in unconfirmed:
            print(f"  {f}: {fields[f]} -> {unconfirmed[f]['value']} not confirmed  [{unconfirmed[f]['evidence']}]")
    for f, d in out.items():
        mark = '' if d['value'] == d['reference'] else ' MOVED'
        print(f"  {f}: {d['reference']} -> {d['value']}{mark}  [{d['evidence']}]")
    if args.out:
        sources = {f for d in out.values() for f in d.get('functions', [])}
        code = d3d_layout_code.digests(inventory.generated_dirs(generated_of(args.title, args.folder)), sources)
        if set(code) != sources:
            sys.exit(f"{args.title}: not in its generated code: {', '.join(sorted(sources - set(code)))}")
        Path(args.out).write_text(json.dumps({'_comment': f'D3dLayout of {args.title} (any360::xdk::D3dLayout), read by '
                                                          f'tools/d3d_layout_map.py from the functions of its D3D runtime '
                                                          f'paired with those of {args.reference} (whose values are the '
                                                          f'defaults). unknown: no evidence; the natives that read those '
                                                          f'fields are not bound in this title. code: a '
                                                          f'digest of the instructions of each function named here '
                                                          f'(tools/d3d_layout_code.py).',
                                              'reference': args.reference, **({'folder': args.folder} if args.folder else {}),
                                              'fields': out, 'unknown': unknown,
                                              'unknown_reference': {f: fields[f] for f in unknown},
                                              'unconfirmed': {f: d for f, d in unconfirmed.items() if f in unknown},
                                              'code': dict(sorted(code.items()))},
                                             indent=1) + '\n', encoding='utf-8')
    return 0


if __name__ == '__main__':
    sys.exit(main())
