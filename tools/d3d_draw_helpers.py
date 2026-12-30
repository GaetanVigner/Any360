#!/usr/bin/env python3
"""The helpers a title's draws call, read from the title's own code: what d3d_draw::g_runtime holds for DrawIndexed,
DrawVertices and SetPredication (layer/host/rexglue/include/any360/host/d3d_draw.h).

    python -I tools/d3d_draw_helpers.py <title> [<title> ...]     the functions and the table, as a port sets it
    python -I tools/d3d_draw_helpers.py --learn <title> [...]     every function near a shape, its shape's digest

A function is taken when all of its instructions are those of a shape of SHAPES: the device's offsets by their names in
the title's d3d_layout.json (an offset of no read field is refused), the predicated-query variant's bit by query_mask,
the calls by the arguments they are given. Far Cry 3's build flushes the 0x2300 registers after the bool constants, then
one group more, asked for by a byte `late_of` reads: its draws are bound by DrawIndexedWith and DrawVerticesWith. Anything else is refused with the reason, and a helper two functions
disagree on too. SHAPES holds the shapes host_d3d_own_draw_tests runs against the natives, nothing else.
Standard library only, Python 3.8.
"""
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_draw_fields  # noqa: E402

SLOTS = ('make_room', 'upload_constants', 'upload_words', 'flush_shaders', 'flush_state', 'flush_misc', 'flush_waits',
         'flush_late', 'list_block')
# The helpers in the order a draw calls them, `list_block` in the predicated-query variant.
CALLS = {
    'DrawIndexed': ('upload_constants',) * 2 + ('flush_shaders', 'flush_state') + ('upload_words',) * 4 + ('flush_misc',)
    + ('upload_words',) * 3 + ('flush_waits', 'upload_words', 'make_room', 'list_block'),
    'SetPredication': ('make_room',),
}
CALLS['DrawVertices'] = CALLS['DrawIndexed']
# The same in the build with the late group.
LATE_CALLS = CALLS['DrawIndexed'][:9] + ('upload_words',) * 2 + (
    'flush_waits', 'upload_words', 'upload_words', 'flush_late', 'make_room', 'list_block')
LATE = [r'rldicr (r\d+),r\d+,0,1$', r'cmpldi cr6,r\d+,0$', r'beq cr6,', r'lbz r\d+,(\d+)\(r31\)$', r'rlwinm\. r\d+,r\d+,0,0,24$',
        r'bne ', r'rlwinm\. r\d+,r\d+,0,25,25$', r'beq ', r'mr r3,r31$', r'bl ']
SHAPES = {
    'DrawIndexed': {'7dc6684ac982dcf3',   # Crackdown, Forza Motorsport 2
                    '9a5043c72c15e10f',   # The Simpsons Game, GTA IV, Burnout Paradise
                    'b8c306cc18b96068',   # Split/Second, Call of Duty: Black Ops
                    '6a0652c3e6172193',   # SvR 2009, Fable II
                    'dfafa1138155c6b8'},  # Far Cry 3
    'DrawVertices': {'8019c24e96b234c5',   # Crackdown, Forza Motorsport 2
                     '7d0a73503349cefb',   # The Simpsons Game, GTA IV, Burnout Paradise
                     '0a2d437bee1ec882',   # Mirror's Edge, Fable II
                     '442f21a32936facf',   # Split/Second, Call of Duty: Black Ops
                     'fc9f76882fcdf8b6'},  # Far Cry 3
    'SetPredication': {'89dc72b2711d779e',   # Crackdown, Forza Motorsport 2
                       'b83f4117bae9c3c7',   # Sonic the Hedgehog
                       'd992f4ac5d00066e',   # GTA IV, Burnout Paradise
                       'f9c9d0b7af81dacc',   # The Simpsons Game
                       'eaa0be1cf80bdde5',   # Mirror's Edge, SvR 2009, Fable II
                       'a8a181991841ebc3'},  # Split/Second, Call of Duty: Black Ops, Far Cry 3
}
# The argument each kind's native writes to a register, and that register.
WRITTEN = {'DrawIndexed': ('r5', 0x2102)}
FIELDS = ('float_dirty[0]', 'float_dirty[1]', 'state_dirty', 'fetch_dirty', 'constant_dirty', 'state_busy', 'depth_word',
          'depth_control', 'mirror_2180', 'surface_info', 'mirror_2100', 'mirror_2280', 'mirror_2300', 'poly_offset',
          'bool_constants[0]', 'command_cursor', 'command_end', 'vertex_declaration', 'tiling_flags', 'tiling_options',
          'bin_mask_set', 'tiling_pending[0]', 'tiling_pending[1]')
CALL = re.compile(r'bl 0x([0-9a-f]{8})$')
TARGET = re.compile(r'0x([0-9a-f]{8})$')


class Refused(Exception):
    pass


def kind_of(asm):
    """Which native a function may be, by what no other holds; None: none of them."""
    if d3d_draw_fields.bins(asm):
        return 'SetPredication'
    if 'li r5,18688' not in asm or not any(re.match(r'ori r\d+,r\d+,8705$', i) for i in asm):
        return None
    # The packet's initiator: 32-bit indices, or no indices.
    return 'DrawIndexed' if any(re.match(r'ori r\d+,r\d+,2048$', i) for i in asm) else 'DrawVertices'


def names_of(values):
    """{device offset: its name}; `values`: {field: value} of the title's layout, the unread ones absent."""
    names = {}

    def add(offset, name):
        names.setdefault(offset, name)
    for field in FIELDS:
        if field in values:
            add(values[field], field)
    for i in (0, 1):
        if f'float_constant_base[{i}]' in values:
            add(16 * values[f'float_constant_base[{i}]'], f'float_constant_base[{i}]')
    if 'tiling_pending[0]' in values:
        add(values['tiling_pending[0]'] + 1, 'ids')
    for field, count in (('surfaces', 5), ('tiled_surfaces', 5), ('tile_bins', 2), ('tiling_bins_set', 2)):
        if field in values:
            for i in range(count):
                add(values[field] + 4 * i, f'{field}+{4 * i}')
    return names


def query_bit(ins, mask):
    """`ins` with the query variant's bit by name when it tests, clears or puts that bit of a flags byte."""
    bit = 31 - mask.bit_length() + 1 if mask and not mask & (mask - 1) else None
    if bit is None:
        return ins
    clear = f'0,0,{bit - 1}' if bit == 31 else f'0,{bit + 1},{bit - 1}'  # rlwinm's mask without the bit
    test = rf'clrlwi\. (r\d+),(r\d+),31$' if bit == 31 else rf'rlwinm\. (r\d+),(r\d+),0,{bit},{bit}$'
    m = re.match(test, ins)
    if m:
        return 'QUERY? %s,%s' % m.groups()
    m = re.match(rf'rlwinm (r\d+),(r\d+),{clear}$', ins)
    return 'QUERY- %s,%s' % m.groups() if m else ins


def normal(address, asm, kind, names, mask):
    """(the instructions without the title's places, [call targets], the primitive table's address or None)."""
    out, calls, made, table = [], [], {}, None
    first = next((i for i, ins in enumerate(asm) if i > 1 and CALL.match(ins)), 0)
    # The predicated-query variant's list block: its descriptor, `addi r3,r31,N`.
    at = list_of(asm, names)
    listed = {at + k: 'LIST+%d' % k for k in (0, 8, 12, 16)} if at else {}
    if kind != 'SetPredication' and late_of(asm):
        listed[late_of(asm)] = 'LATE'
    for i, ins in enumerate(asm):
        m = CALL.match(ins)
        if m and i > 1:
            calls.append(int(m.group(1), 16))
            out.append('call')
            continue
        m = TARGET.search(ins)
        if m:
            at = int(m.group(1), 16)
            inside = address <= at < address + 4 * len(asm)
            out.append(ins[:m.start()] + ('@%d' % ((at - address) // 4) if inside else 'frame'))
            continue
        m = re.match(r'lis (r\d+),(-?\d+)$', ins)
        if m:
            made[m.group(1)] = int(m.group(2))
        m = re.match(r'addi (r\d+),(r\d+),(-?\d+)$', ins)
        if m and kind != 'SetPredication' and table is None and m.group(2) in made and i and any(
                re.match(r'lwzx r\d+,r\d+,%s$' % m.group(1), s) for s in asm[i:]):
            table = ((made[m.group(2)] << 16) + int(m.group(3))) & 0xFFFFFFFF
            high = max(j for j, s in enumerate(asm[:i]) if s == 'lis %s,%d' % (m.group(2), made[m.group(2)]))
            out[high] = 'lis %s,TABLE' % m.group(2)
            out.append('addi %s,%s,TABLE' % (m.group(1), m.group(2)))
            continue
        device = '(?:r31|r3)' if i < first else 'r31'
        m = re.match(r'(addi r\d+,)%s,(\d+)$' % device, ins)
        if m:
            at = int(m.group(2))
            if at not in names and at not in listed:
                raise Refused('%s: +%d is no field read' % (ins, at))
            out.append(m.group(1) + (names.get(at) or listed[at]))
            continue
        m = re.match(r'(\w+ r\d+,)(\d+)\(%s\)$' % device, ins)
        if m:
            at = int(m.group(2))
            if at not in names and at not in listed:
                raise Refused('%s: +%d is no field read' % (ins, at))
            out.append(m.group(1) + (names.get(at) or listed[at]))
            continue
        out.append(query_bit(ins, mask))
    return out, calls, table


def late_of(asm):
    """The offset of the byte that asks for the late group (its bits 0x80 and 0x40); 0 when the function has none."""
    for i in range(len(asm) - len(LATE) + 1):
        found = [re.match(p, s) for p, s in zip(LATE, asm[i:])]
        if all(found):
            return int(found[3].group(1))
    return 0


def list_of(asm, names):
    """The offset of the list block's descriptor in the device; 0 when the function has none."""
    at = {int(m.group(1)) for m in (re.match(r'addi r3,r31,(\d+)$', ins) for ins in asm) if m} - set(names)
    return at.pop() if len(at) == 1 else 0


def digest(lines):
    return hashlib.sha256('\n'.join(lines).encode('ascii')).hexdigest()[:16]


def argument_read(asm, register):
    """Whether the function reads the value `register` comes in with: its first use is not a write of it."""
    first = next((s for s in asm if re.search(r'\b%s\b' % register, s)), None)
    if first is None:
        return False
    operands = first.split(' ', 1)[1]
    return bool(re.match(r'(?:st|cmp)', first)) or bool(re.search(r'\b%s\b' % register, operands.partition(',')[2]))


def read_one(address, asm, values):
    """(kind, {slot: address}, the primitive table, digest); None for a function of none of the three; Refused."""
    kind = kind_of(asm)
    if not kind:
        return None
    lines, calls, table = normal(address, asm, kind, names_of(values), values.get('query_mask'))
    if kind in WRITTEN and not argument_read(asm, WRITTEN[kind][0]):
        raise Refused('its %s is not read: the native writes it to register 0x%04X' % WRITTEN[kind])
    order = LATE_CALLS if kind != 'SetPredication' and late_of(asm) else CALLS[kind]
    if len(calls) != len(order):
        raise Refused('%d calls, not %d' % (len(calls), len(order)))
    slots = {}
    for slot, target in zip(order, calls):
        if slots.setdefault(slot, target) != target:
            raise Refused('%s at two addresses: %08X, %08X' % (slot, slots[slot], target))
    if kind != 'SetPredication' and table is None:
        raise Refused('no primitive table address')
    return kind, slots, table, digest([kind] + lines)


def read(bodies, values):
    """({address: (kind, digest)} taken, {slot: address, 'primitive_table': address}, [(address, reason)] refused)."""
    taken, table, refused = {}, {}, []
    for name, asm in sorted(bodies.items()):
        address = int(name[-8:], 16)
        try:
            got = read_one(address, asm, values)
            if got is None:
                continue
            kind, slots, primitives, shape = got
            if shape not in SHAPES.get(kind, ()):
                raise Refused('a %s of a shape not tested (%s)' % (kind, shape))
            if primitives is not None:
                slots['primitive_table'] = primitives
            differ = [s for s, a in slots.items() if table.get(s, a) != a]
            if differ:
                raise Refused('%s at another address than in the title\'s other draws' % ', '.join(differ))
        except Refused as e:
            refused.append((address, str(e)))
            continue
        table.update(slots)
        taken[address] = (kind, shape)
    return taken, table, refused


def layout_values(title):
    data = json.loads((ROOT / 'titles' / title / 'd3d_layout.json').read_text(encoding='utf-8'))
    return {f: d['value'] for f, d in data['fields'].items()}


def title_bodies(title, folder):
    """{name: instructions} of the D3D functions of a title's generated folder, the draws its linker placed apart too."""
    import d3d_layout_map
    ranges, bodies = d3d_layout_map.d3d_range(title), d3d_layout_map.raw_bodies(title, folder)
    return {n: a for n, a in bodies.items() if d3d_layout_map.in_ranges(n, ranges) or kind_of(a)}


def handler_of(kind, late):
    """The handler that binds a function of `kind`, `late` its late_of."""
    if kind == 'SetPredication':
        return 'SetPredicationOrOriginal'
    return '%sWith<%d>' % (kind, late) if late else kind + 'OrOriginal'


def values_of(title):
    if title != 'crackdown':
        return layout_values(title)
    import d3d_layout_map
    return d3d_layout_map.layout_defaults()


def lines_for(table):
    lines = ['rt.%s = &sub_%08X;' % (slot, table[slot]) for slot in SLOTS if slot in table]
    if 'primitive_table' in table:
        lines.append('rt.primitive_table = 0x%08Xu;' % table['primitive_table'])
    return lines


def main():
    args = sys.argv[1:]
    learn = args[:1] == ['--learn']
    if learn:
        args = args[1:]
    if not args:
        sys.exit(__doc__)
    from d3d_texture_models import folders
    for title in args:
        values = values_of(title)
        for generated in folders(title):
            bodies, where = title_bodies(title, generated.name), '%s %s' % (title, generated.name)
            if learn:
                for name, asm in sorted(bodies.items()):
                    try:
                        got = read_one(int(name[-8:], 16), asm, values)
                    except Refused as e:
                        print('%s %s: %s' % (where, name, e))
                        continue
                    if got:
                        print('%s %s %s %s%s' % (where, name, got[0], got[3],
                                                 '' if got[3] in SHAPES[got[0]] else ' NOT TESTED'))
                continue
            taken, table, refused = read(bodies, values)
            for address, (kind, shape) in taken.items():
                late = late_of(next(a for n, a in bodies.items() if int(n[-8:], 16) == address))
                print('%s sub_%08X: %s (%s)  ANY360_D3D_BIND(%08X, %s)' % (
                    where, address, kind, shape, address, handler_of(kind, late)))
            for address, reason in refused:
                print('%s sub_%08X: refused: %s' % (where, address, reason))
            for line in lines_for(table):
                print('  ' + line)
    return 0


if __name__ == '__main__':
    sys.exit(main())
