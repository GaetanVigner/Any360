#!/usr/bin/env python3
"""Fields of the device's layout read where the title's draws use them.

    python tools/d3d_draw_fields.py <title> [<title> ...]

  bool_constants[0]   the source of the flush's upload of registers 0x4900 on (`li r5,18688`, `lis r4,-256`: 8 words):
                      the bool constants
  depth_control, mirror_2180, surface_info, mirror_2100, mirror_2280, mirror_2300, poly_offset
                      the sources of the flush's other uploads, each by its first register and by the bits it takes
  command_end         the word the draws compare the command cursor with before they ask for room
  vertex_declaration  the pointer whose words 0 and 24 the indexed draws read: the index buffer
  surfaces, tiled_surfaces, bin_mask_set   the five pairs SetPredication compares, the first of a pair the one it also
                      compares with 0, and the word it puts at 0 for no tile, 1 for some
  tiling_pending[0]   the byte before the ids DRAW_INDX's query word is taken from: the word is the id at
                      `ids + the byte at tiling_pending[1]`, bit 8 put in it when that byte is not 0
  tiling_pending[1]   that byte
  tiling_flags        the byte the draws load beside it and test one bit of before they put bit 8 in the word
  query_mask          that bit: the draw is then the predicated-query variant
  tile_bins           the word SetPredication writes after SET_BIN_MASK_LO's header (0xC0006000): the mask set
  tiling_bins_set     the other word it puts its tiles (r4) in, the next one 0

A value is given when every function with the shape gives the same, nothing otherwise.
Standard library only, Python 3.8.
"""
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))

import d3d_flag_bits  # noqa: E402

FIELDS = ('bool_constants[0]', 'tiling_pending[0]', 'tiling_pending[1]', 'tiling_flags', 'query_mask', 'tile_bins',
          'tiling_bins_set', 'depth_control', 'mirror_2180', 'surface_info', 'mirror_2100', 'mirror_2280', 'mirror_2300',
          'poly_offset', 'command_end', 'vertex_declaration', 'surfaces', 'tiled_surfaces', 'bin_mask_set')
# The flush's uploads: the first register, the field its source is, and the shift and last bit that take its dirty bits.
GROUPS = {8704: ('depth_control', 52, 11), 8576: ('mirror_2180', 47, 4), 8192: ('surface_info', 6, 15),
          8448: ('mirror_2100', 22, 20), 8832: ('mirror_2280', 9, 20), 8960: ('mirror_2300', 26, 37),
          9088: ('poly_offset', 18, 7)}
ENDS = re.compile(r'(?:b\w*|loc_\w+:?)(?: |$)')
REACH = 24  # instructions between the depth's load and the id's bit 8


def uploads(asm, register=18688, mask=r'lis r4,-256$'):
    """{offset} of the sources of the uploads of `register` on (0x4900: 8 words), the dirty bits taken by `mask`."""
    out = set()
    for i, ins in enumerate(asm):
        if ins != f'li r5,{register}':
            continue
        first = i
        while first and not ENDS.match(asm[first - 1]):
            first -= 1
        last = i
        while last + 1 < len(asm) and not ENDS.match(asm[last + 1]):
            last += 1
        if last + 1 == len(asm) or not asm[last + 1].startswith('bl '):
            continue
        block = asm[first:last + 1]
        sources = [m for m in (re.match(r'addi r6,(r\d+),(\d+)$', s) for s in block) if m]
        if len(sources) == 1 and any(re.match(mask, s) for s in block) and f'mr r3,{sources[0].group(1)}' in block:
            out.add(int(sources[0].group(2)))
    return out


def ids(asm, depth):
    """{offset} of the ids a query word is taken from, `depth` the offset of the byte that says which."""
    out = set()
    for i, ins in enumerate(asm):
        m = re.match(rf'lbz (r\d+),{depth}\((r\d+)\)$', ins)
        if not m or m.group(2) == 'r1':
            continue
        index, device = m.groups()
        for j in range(i + 1, min(i + REACH, len(asm))):
            load = re.match(rf'lbzx (r\d+),(r\d+),{index}$', asm[j])
            if load:
                word, base = load.groups()
                bit = any(re.match(rf'rlwimi {word},r\d+,8,23,23$', s) for s in asm[j + 1:j + REACH])
                bases = [re.match(r'addi r\d+,(r\d+),(\d+)$', s) for s in asm[:j] if re.match(rf'\w+ {base},', s)]
                if bit and len(bases) == 1 and bases[0] and bases[0].group(1) == device:
                    out.add(int(bases[0].group(2)))
                break
            if re.match(rf'\w+\.? {index},', asm[j]):
                break
    return out


def before(asm, i, register, reach=REACH):
    """The last instruction before `i` that writes `register`, within `reach`: (its index, itself); (None, '') without."""
    for j in range(i - 1, max(-1, i - reach), -1):
        if re.match(rf'(?!st|cmp)\w+\.? {register},', asm[j]):
            return j, asm[j]
    return None, ''


def words(asm):
    """{(the ids' offset, the offset of the byte that says which, the flags byte's offset, its bit tested)} of the draws'
    query word: the id at the byte, bit 8 put in it from that byte; the last two None when no flag is tested there."""
    out = set()
    for i, ins in enumerate(asm):
        m = re.match(r'rlwimi (r\d+),r\d+,8,23,23$', ins)
        if not m:
            continue
        at, load = before(asm, i, m.group(1))
        indexed = re.match(r'lbzx r\d+,(r\d+),(r\d+)$', load)
        plain = re.match(r'lbz r\d+,(\d+)\((r\d+)\)$', load)
        if indexed:
            added = re.match(r'addi r\d+,(r\d+),(\d+)$', before(asm, at, indexed.group(1), len(asm))[1])
            if not added:
                continue
            device, ids_at = added.group(1), int(added.group(2))
            index, which = before(asm, at, indexed.group(2))
        elif plain:
            where, total = before(asm, at, plain.group(2))
            added = re.match(r'add r\d+,(r\d+),(r\d+)$', total)
            if not added:
                continue
            device, ids_at = added.group(2), int(plain.group(1))
            index, which = before(asm, where, added.group(1))
        else:
            continue
        byte = re.match(rf'lbz r\d+,(\d+)\({device}\)$', which)
        if not byte or device == 'r1':
            continue
        flags, bit = None, None
        for j in range(max(0, index - 2), i):
            f = re.match(rf'lbz (r\d+),(\d+)\({device}\)$', asm[j])
            if f and f.group(2) != byte.group(1):
                test = next((d3d_flag_bits.tested(s)[1] for s in asm[j + 1:i] if d3d_flag_bits.tested(s)[0] == f.group(1)), None)
                if test:
                    flags, bit = int(f.group(2)), test
        out.add((ids_at, int(byte.group(1)), flags, bit))
    return out


def bins(asm):
    """(tile_bins, tiling_bins_set) of a SetPredication; None for any other function."""
    if 'cmplwi cr6,r4,0' not in asm[:8] or sum(1 for s in asm if s.startswith('bl ')) != 1 or len(asm) > 110:
        return None
    for i, ins in enumerate(asm):
        m = re.match(r'ori (r\d+),\1,24576$', ins)
        if not m or asm[i - 1] != f'lis {m.group(1)},-16384' or asm[i + 1:i + 2] != [f'stwu {m.group(1)},4(r3)']:
            continue
        mask = re.match(r'lwz (r\d+),(\d+)\(r31\)$', asm[i + 2])
        if not mask or asm[i + 3] != f'stwu {mask.group(1)},4(r3)':
            continue
        own = int(mask.group(2))
        puts = [int(p.group(1)) for p in (re.match(r'stw r4,(\d+)\((?:r31|r3)\)$', s) for s in asm) if p]
        others = [n for n in puts if n != own]
        zeros = {int(z.group(1)) for z in (re.match(r'stw r(?!4,)\d+,(\d+)\((?:r31|r3)\)$', s) for s in asm) if z}
        if own in puts and len(others) == 1 and {own + 4, others[0] + 4} <= zeros:
            return own, others[0]
    return None


def room(asm, cursor):
    """{offset} of the words compared with the command cursor (at `cursor`) before a call for room on the same device."""
    out = set()
    for i, ins in enumerate(asm):
        m = re.match(r'cmplw cr6,(r\d+),(r\d+)$', ins)
        if not m or i + 3 >= len(asm) or not asm[i + 1].startswith('ble cr6,') or not asm[i + 3].startswith('bl '):
            continue
        device = re.match(r'mr r3,(r\d+)$', asm[i + 2])
        words = [re.match(r'lwz r\d+,(\d+)\((r\d+)\)$', before(asm, i, r)[1]) for r in m.groups()]
        if device and all(words) and {w.group(2) for w in words} == {device.group(1)} and int(words[0].group(1)) == cursor:
            out.add(int(words[1].group(1)))
    return out


def index_buffer(asm):
    """{offset} of the device's pointers whose words 0 and 24 a draw reads."""
    out = set()
    for i, ins in enumerate(asm):
        m = re.match(r'lwz (r\d+),(\d+)\(r31\)$', ins)
        if not m:
            continue
        end = next((j for j in range(i + 1, len(asm)) if re.match(rf'(?!st|cmp)\w+\.? {m.group(1)},', asm[j])), len(asm))
        read_at = {k.group(1) for k in (re.match(rf'lwz r\d+,(\d+)\({m.group(1)}\)$', s) for s in asm[i + 1:end + 1]) if k}
        if read_at == {'0', '24'}:
            out.add(int(m.group(2)))
    return out


def predication(asm):
    """(surfaces, tiled_surfaces, bin_mask_set) of a SetPredication; None when a shape is not there."""
    pairs = []
    for i, ins in enumerate(asm):
        m = re.match(r'cmplw cr6,(r\d+),(r\d+)$', ins)
        if not m or i + 3 >= len(asm) or not asm[i + 1].startswith('beq cr6,') or not asm[i + 3].startswith('bne cr6,'):
            continue
        recorded, bound = (re.match(r'lwz r\d+,(\d+)\(r31\)$', before(asm, i, r)[1]) for r in m.groups())
        if recorded and bound and asm[i + 2] == f'cmplwi cr6,{m.group(2)},0':
            pairs.append((int(bound.group(1)), int(recorded.group(1))))
    if len(pairs) != 5 or pairs != [(pairs[0][0] + 4 * k, pairs[0][1] + 4 * k) for k in range(5)]:
        return None
    puts = defaultdict(set)
    for i, ins in enumerate(asm):
        m = re.match(r'stw (r\d+),(\d+)\((?:r31|r3)\)$', ins)
        value = m and re.match(r'li r\d+,(-?\d+)$', before(asm, i, m.group(1), len(asm))[1])
        if m:
            puts[int(m.group(2))].add(int(value.group(1)) if value else None)
    sets = [at for at, values in puts.items() if values == {0, 1}]
    return (*pairs[0], sets[0]) if len(sets) == 1 else None


def read(bodies, fields, everywhere=None):
    """{field: (value, evidence, functions)} from a title's D3D functions; `fields`: {field: offset} of its layout;
    `everywhere`: all the title's functions, for the draws and SetPredication when its linker placed them apart."""
    draws = {name: found for name, found in ((n, words(a)) for n, a in bodies.items()) if found}
    if not draws:
        draws = {name: found for name, found in ((n, words(a)) for n, a in (everywhere or {}).items()) if found}
    binned = bodies if any(bins(a) for a in bodies.values()) else everywhere or {}
    found = {field: defaultdict(set) for field in FIELDS}
    for name, asm in binned.items():
        for field, value in zip(('tile_bins', 'tiling_bins_set'), bins(asm) or ()):
            found[field][value].add(name)
        for field, value in zip(('surfaces', 'tiled_surfaces', 'bin_mask_set'), bins(asm) and predication(asm) or ()):
            found[field][value].add(name)
    for name in draws:
        asm = (everywhere or bodies).get(name) or bodies[name]
        for register, (field, shift, last) in GROUPS.items():
            for value in uploads(asm, register, rf'rldicr r4,r\d+,{shift},{last}$'):
                found[field][value].add(name)
        if fields.get('command_cursor') is not None:
            for value in room(asm, fields['command_cursor']):
                found['command_end'][value].add(name)
        for value in index_buffer(asm):
            found['vertex_declaration'][value].add(name)
    for name, asm in {**bodies, **{n: (everywhere or bodies).get(n) or bodies[n] for n in draws}}.items():
        for value in uploads(asm):
            found['bool_constants[0]'][value].add(name)
        if fields.get('tiling_pending[1]') is not None:
            for value in ids(asm, fields['tiling_pending[1]']):
                found['tiling_pending[0]'][value - 1].add(name)
    for name, read_words in draws.items():
        for ids_at, which, flags, bit in read_words:
            found['tiling_pending[0]'][ids_at - 1].add(name)
            found['tiling_pending[1]'][which].add(name)
            if flags is not None:
                found['tiling_flags'][flags].add(name)
                found['query_mask'][bit].add(name)
    hows = {'bool_constants[0]': "the source of the flush's upload of registers 0x4900 on",
            'tiling_pending[0]': "the byte before the ids the draws' query word is taken from",
            'tiling_pending[1]': "the byte that says which id the draws' query word is taken from",
            'tiling_flags': "the byte the draws test one bit of beside their query word",
            'query_mask': "the bit the draws test in it beside their query word",
            'tile_bins': "the word SetPredication writes after SET_BIN_MASK_LO's header",
            'tiling_bins_set': "the other word SetPredication puts its tiles in, the next one 0",
            'command_end': 'the word the draws compare the command cursor with before they ask for room',
            'vertex_declaration': 'the pointer whose words 0 and 24 the indexed draws read',
            'surfaces': 'the first of the five pairs SetPredication compares, the one it also compares with 0',
            'tiled_surfaces': 'the first of the five words SetPredication compares the surfaces with',
            'bin_mask_set': 'the word SetPredication puts at 0 for no tile and at 1 for some'}
    hows.update({field: "the source of the draws' upload of registers 0x%04X on" % register
                 for register, (field, _, _) in GROUPS.items()})
    out = {}
    for field, values in found.items():
        if len(values) == 1:
            (value, names), = values.items()
            out[field] = (value, f'{hows[field]}, in {len(names)} function{"s" if len(names) > 1 else ""}', sorted(names)[:4])
    return out


def main():
    import d3d_layout_map
    for title in sys.argv[1:]:
        path = d3d_layout_map.layout_file(title)
        layout = json.loads(path.read_text(encoding='utf-8')) if path.exists() else None
        fields = ({f: d['value'] for f, d in layout['fields'].items()} if layout else d3d_layout_map.layout_defaults())
        bodies = d3d_layout_map.raw_bodies(title, layout.get('folder') if layout else None)
        ranges = d3d_layout_map.d3d_range(title)
        found = read({n: a for n, a in bodies.items() if d3d_layout_map.in_ranges(n, ranges)}, fields, bodies)
        for field in FIELDS:
            print(f'{title} {field}: layout {fields.get(field, "unread")}, '
                  + (f'{found[field][0]}  [{found[field][1]}: {", ".join(found[field][2])}]' if field in found else 'not read'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
