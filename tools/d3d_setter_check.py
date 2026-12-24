#!/usr/bin/env python3
"""A title's D3D functions run beside the reference title's on the same device: is a native that is right for the
reference right for this title, with this title's D3dLayout?

Both functions are the ones of the recompiled code's comments (d3d_layout_map.raw_bodies). They run on the same random
device: a byte of a D3dLayout field has the same value in both, wherever each keeps it, and the dirty words are compared
group by group (tools/d3d_dirty.py). Per function:
  same       every field written, every other byte and every dirty group agree; `unread` lists the offsets the
             title's function touches that no field of its layout covers (the native needs them: a hand reading)
  different  the first call that differs, with what was written
  undecided  a call, an instruction or an address the small interpreter does not follow, or a difference at an offset
             no field covers: nothing is said

What it does not say: the title's code is compared with the reference title's code, never with Any360's C++ native
(host_d3d_limit_bench_<title> check does that, on the pairs of layer/host/rexglue/tests/d3d_title_rows.json); and it
follows only leaf functions of plain integer and load/store instructions. Of the ports' active D3D and runtime binds on
2026-12-23, about 100 could not be followed (calls, atomics, vector and cache instructions, pointers to other objects).

    python tools/d3d_setter_check.py gta4 829C7E18=826AF918 829C87C8=826B0298
    python tools/d3d_setter_check.py tdu                  every D3D function db/xdk.json lists in both titles
"""
import argparse
import json
import random
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import d3d_dirty as dirty  # noqa: E402
import d3d_layout_map as lm  # noqa: E402

ALL = (1 << 64) - 1
DEVICE, ARGUMENT, STACK = 0x40000000, 0x50000000, 0x70001000
DEVICE_BYTES = 0x8000
DIRTY_BYTES = 64          # the device's first words: the dirty groups
STAGES = 26
# The bytes a field covers when it is not one word.
SPANS = {'fetch_constants': STAGES * 24, 'stage_lod_limit': STAGES, 'stage_filter_index': STAGES,
         'sampler_filter_table': 64, 'bool_constants[0]': 16, 'bool_constants[1]': 16, 'int_constants[0]': 64,
         'int_constants[1]': 64, 'wrapping': 8, 'surfaces': 20, 'clip_planes': 96,
         'texture_mip_floor': STAGES, 'texture_mip_ceiling': STAGES, 'color_mask_set': 16, 'target_as_wide': 16,
         'segment_saved': 8, 'blend_color': 16}
SKIPPED = ('dirty_', 'float_c', 'device_bytes', 'blend_extent')


class Undecided(Exception):
    pass


def signed(value, bits=32):
    value &= (1 << bits) - 1
    return value - (1 << bits) if value >> (bits - 1) else value


def taken(condition, flags):
    lt, gt, eq = flags
    return {'eq': eq, 'ne': not eq, 'lt': lt, 'gt': gt, 'le': not gt, 'ge': not lt}[condition]


def run(asm, start, arguments, load, store):
    """Runs a function's instructions; load(address, bytes) and store(address, bytes, value) see everything but the
    stack."""
    r = {i: 0x1111111100000000 + i * 0x01010101 for i in range(32)}
    r[1] = STACK
    r.update(arguments)
    f = {i: 0x3FF0000000000000 + i * 0x0123456789 for i in range(32)}
    cr, stack, carry, pc = {}, {}, 0, 0

    def on_stack(a):
        return STACK - 0x1000 <= a < STACK + 0x1000

    def address(o, indexed):
        if indexed:
            return ((r[int(o[1][1:])] if o[1] != 'r0' else 0) + r[int(o[2][1:])]) & 0xFFFFFFFF
        m = lm.DISP.match(o[1])
        return (r[int(m.group(2)[1:])] + int(m.group(1))) & 0xFFFFFFFF

    def read(a, size):
        return stack.get((a, size), 0) if on_stack(a) else load(a, size)

    def write(a, size, value):
        value &= (1 << 8 * size) - 1
        if not on_stack(a):
            store(a, size, value)
            return
        stack[(a, size)] = value
        if size == 8:
            stack[(a, 4)], stack[(a + 4, 4)] = value >> 32, value & 0xFFFFFFFF

    for _ in range(4000):
        if pc >= len(asm):
            return r
        name, _, rest = asm[pc].partition(' ')
        pc += 1
        o = [x.strip() for x in rest.split(',')] if rest else []
        record, name = name.endswith('.'), name.rstrip('.')
        if name == 'blr':
            return r
        if name in ('mflr', 'mtlr'):
            continue
        if name in ('b', 'bl'):
            target = int(o[0], 16)
            if name == 'bl' and pc == 2:      # the prologue's register save
                continue
            if name == 'bl':
                raise Undecided('calls ' + o[0])
            if not start <= target < start + 4 * len(asm):     # the epilogue's register restore
                return r
            pc = (target - start) // 4
            continue
        m = re.fullmatch(r'b(eq|ne|lt|gt|le|ge)(lr)?', name)
        if m:
            flags = cr[o[0] if o and o[0].startswith('cr') else 'cr0']
            if taken(m.group(1), flags):
                if m.group(2):
                    return r
                pc = (int(o[-1], 16) - start) // 4
            continue
        if name in ('cmplw', 'cmplwi', 'cmpw', 'cmpwi', 'cmpld', 'cmpldi'):
            x = r[int(o[-2][1:])]
            y = r[int(o[-1][1:])] if o[-1].startswith('r') else int(o[-1])
            if name.startswith('cmplw'):
                x, y = x & 0xFFFFFFFF, y & 0xFFFFFFFF
            elif name.startswith('cmpw'):
                x, y = signed(x), signed(y)
            cr[o[0] if o[0].startswith('cr') else 'cr0'] = (x < y, x > y, x == y)
            continue
        m = re.fullmatch(r'(l|st)(d|wz|w|hz|h|bz|b|fs|fd)(u?)(x?)', name)
        if m and (m.group(2) in ('d', 'fs', 'fd') or (m.group(1) == 'l') == m.group(2).endswith('z')):
            size = {'d': 8, 'w': 4, 'h': 2, 'b': 1, 'fs': 4, 'fd': 8}[m.group(2).rstrip('z')]
            a, bank = address(o, m.group(4)), f if m.group(2)[0] == 'f' else r
            if m.group(1) == 'l':
                bank[int(o[0][1:])] = read(a, size)
            else:
                write(a, size, bank[int(o[0][1:])])
            if m.group(3):
                r[int((o[1] if m.group(4) else lm.DISP.match(o[1]).group(2))[1:])] = a
            continue

        def g(i):
            return r[int(o[i][1:])] if o[i].startswith('r') else int(o[i], 0)

        if name in ('li', 'mr'):
            v = g(1)
        elif name == 'lis':
            v = g(1) << 16
        elif name in ('addi', 'add', 'addic'):
            v = g(1) + g(2)
            carry = int(g(1) + (g(2) & ALL) > ALL) if name == 'addic' else carry
        elif name == 'addis':
            v = g(1) + (g(2) << 16)
        elif name in ('subf', 'subfic'):
            v = g(2) - g(1)
            carry = int(g(1) <= (g(2) & ALL)) if name == 'subfic' else carry
        elif name in ('subfe', 'adde', 'addze'):
            total = (~g(1) & ALL if name == 'subfe' else g(1)) + (g(2) if name != 'addze' else 0) + carry
            v, carry = total, total >> 64
        elif name == 'srawi':
            x, k = signed(g(1)), int(o[2])
            v, carry = x >> k, int(x < 0 and x & ((1 << k) - 1) != 0)
        elif name == 'mulli':
            v = g(1) * g(2)
        elif name == 'neg':
            v = -g(1)
        elif name == 'extsw':
            v = signed(g(1))
        elif name == 'not':
            v = ~g(1)
        elif name in ('or', 'ori'):
            v = g(1) | g(2)
        elif name == 'oris':
            v = g(1) | g(2) << 16
        elif name in ('and', 'andi'):
            v = g(1) & g(2)
        elif name == 'andc':
            v = g(1) & ~g(2)
        elif name == 'nor':
            v = ~(g(1) | g(2))
        elif name in ('xor', 'xori'):
            v = g(1) ^ g(2)
        elif name in ('slw', 'srw'):
            k, x = g(2) & 63, g(1) & 0xFFFFFFFF
            v = 0 if k > 31 else x << k & 0xFFFFFFFF if name == 'slw' else x >> k
        elif name in ('sld', 'srd'):
            k = g(2) & 127
            v = 0 if k > 63 else g(1) << k if name == 'sld' else g(1) >> k
        elif name == 'cntlzw':
            v = 32 - (g(1) & 0xFFFFFFFF).bit_length()
        elif name == 'cntlzd':
            v = 64 - g(1).bit_length()
        elif name in ('rlwinm', 'rlwimi', 'rotlwi', 'clrlwi'):
            shift, first, last = {'rotlwi': (int(o[2]), 0, 31), 'clrlwi': (0, int(o[2]), 31)}.get(name) or map(int, o[2:5])
            x = g(1) & 0xFFFFFFFF
            x = (x << shift | x >> (32 - shift)) & 0xFFFFFFFF
            mask = dirty.mask32(first, last)
            v = x & mask | (r[int(o[0][1:])] & ~mask if name == 'rlwimi' else 0)
        elif name == 'rldicr':
            v = dirty.rotl64(g(1), int(o[2])) & dirty.mask64(0, int(o[3]))
        elif name == 'rldicl':
            v = dirty.rotl64(g(1), int(o[2])) & dirty.mask64(int(o[3]), 63)
        elif name == 'clrldi':
            v = g(1) & ALL >> int(o[2])
        else:
            raise Undecided('instruction ' + name)
        r[int(o[0][1:])] = v & ALL
        if record:
            x = signed(v)
            cr['cr0'] = (x < 0, x > 0, x == 0)
    raise Undecided('no end')


class Side:
    """One title's code and where its device keeps each field: fields {name: offset}, dirty groups in place."""

    def __init__(self, bodies, fields, reference):
        self.bodies, self.reference = bodies, reference
        self.places = sorted(((fields[k], SPANS.get(k, 4), v, k) for k, v in reference.items()
                              if k in fields and v < 0x80000000 and not k.startswith(SKIPPED)
                              and k not in lm.VALUES | lm.FRAMES | lm.HEADER), key=lambda p: (p[1] == 4, p))
        self.table = fields.get('sampler_filter_table')
        self.groups = [(group[0], fields[f'dirty_word[{i}]'], fields[f'dirty_top[{i}]'], group[3])
                       for i, group in enumerate(dirty.GROUPS) if f'dirty_word[{i}]' in fields and f'dirty_top[{i}]' in fields]

    def place(self, a, size, own):
        """(kind, offset) an address is compared under: a field's bytes at the reference's offset."""
        if DEVICE <= a < DEVICE + DEVICE_BYTES:
            offset = a - DEVICE
            if offset < DIRTY_BYTES:
                return 'dirty', offset
            if own is None:
                return 'device', offset
            for base, span, reference, name in self.places:
                if base <= offset < base + span:
                    return 'device', reference + offset - base
            own.add(offset)
            return 'unread', offset
        if ARGUMENT <= a < ARGUMENT + 0x1000:
            return 'argument', a
        if self.table and self.table <= a < self.table + 64:
            return 'table', a - self.table
        raise Undecided(f'reads 0x{a:08X}, outside the device')

    def call(self, function, seed, r4, r5, own):
        """The bytes written {(kind, offset): value} and the dirty marks of one call."""
        written, words = {}, {}

        def start(kind, offset):
            # A stage's filter index picks an entry of the title's table: an index the setters store.
            stage = kind == 'device' and 0 <= offset - self.reference['stage_filter_index'] < STAGES
            return random.Random(f'{seed} {kind} {offset}').randrange(6 if stage else 256)

        def load(a, size):
            kind, offset = self.place(a, size, own)
            if kind == 'dirty':
                return words.get(offset, 0)
            return int.from_bytes(bytes(written.get((kind, offset + i), start(kind, offset + i)) for i in range(size)), 'big')

        def store(a, size, value):
            kind, offset = self.place(a, size, own)
            if kind == 'dirty':
                words[offset] = value
                return
            for i, b in enumerate(value.to_bytes(size, 'big')):
                written[(kind, offset + i)] = b

        run(self.bodies[function], int(function[4:], 16), {3: DEVICE, 4: r4, 5: r5, 6: 1}, load, store)
        marks = set()
        for offset, value in words.items():
            for name, word, top, width in self.groups:
                bits = value >> (top - width + 1) & ((1 << width) - 1) if word == offset else 0
                if bits:
                    marks.add((name, bits))
                    value &= ~(bits << (top - width + 1))
            if value:
                marks.add((f'+{offset}, in no group', value))
        return written, marks


def compare(title, function, reference, reference_function, calls=40):
    """('same' | 'different' | 'undecided', why, the title's offsets touched that no field of its layout covers)."""
    first, value = None, first_is_value(reference, reference_function)
    for pointer in (None, 4, 5):        # the argument that is a pointer, when the function reads through one
        unread = set()
        try:
            for i in range(calls):
                rng = random.Random(i)
                r4 = ARGUMENT if pointer == 4 else rng.randrange(6 if pointer == 5 else STAGES)
                r5 = ARGUMENT if pointer == 5 else rng.choice([0, 1, 2, 3, 4, 5])
                if i % 4 == 3:          # a render state's value: any word
                    r4 = r4 if pointer else rng.getrandbits(32) if value else r4
                    r5 = r5 if pointer == 5 else rng.getrandbits(5)
                a, b = title.call(function, i, r4, r5, unread), reference.call(reference_function, i, r4, r5, None)
                if a != b and unread:
                    return 'undecided', 'the layout covers none of the offsets listed', sorted(unread)
                if a != b:
                    which = 'bytes' if a[0] != b[0] else 'dirty bits'
                    delta = sorted(set(a[0].items()) ^ set(b[0].items()), key=str)[:4] if a[0] != b[0] else (sorted(a[1]), sorted(b[1]))
                    return 'different', f'{which}, r4={r4:#x} r5={r5:#x}: {delta}', sorted(unread)
            return 'same', '', sorted(unread)
        except (Undecided, KeyError) as e:
            first = first or e
            if 'outside the device' not in str(e):
                break
    return 'undecided', str(first), []


def first_is_value(side, function):
    """r4 is a value, not a stage or a register: nothing the function does with it reaches an address."""
    index = {'r4'}
    for line in side.bodies[function]:
        o = re.split(r'[ ,()]', line)
        if len(o) > 2 and index & set(o[2:]):
            if o[0].rstrip('.') in ('add', 'mulli', 'addi') or o[0].endswith('x'):
                return False
            if o[0].rstrip('.') in ('mr', 'rlwinm', 'rotlwi', 'clrlwi'):
                index.add(o[1])
    return True


def side(title, layout=None):
    """A title's Side: its generated code and its committed layout (the defaults for the reference)."""
    reference = lm.layout_defaults()
    if layout is None:
        path = lm.ROOT / 'titles' / title / 'd3d_layout.json'
        layout = ({f: v['value'] for f, v in json.loads(path.read_text(encoding='utf-8'))['fields'].items()}
                  if path.exists() else reference)
    return Side(lm.raw_bodies(title), layout, reference)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('title')
    ap.add_argument('functions', nargs='*', help='ADDRESS=ADDRESS in the reference (hex); none: all db/xdk.json lists')
    ap.add_argument('--reference', default='crackdown')
    args = ap.parse_args()
    title, reference = side(args.title), side(args.reference)
    if args.functions:
        names = lm.names_of(args.reference)
        pairs = [('sub_' + r.upper(), 'sub_' + t.upper()) for t, r in (q.split('=') for q in args.functions)]
        pairs = [(r, t, names.get(r, r)) for r, t in pairs]
    else:
        pairs = lm.known_pairs(args.reference, args.title, reference.bodies, title.bodies)
    failures = 0
    for r, t, name in pairs:
        verdict, why, unread = compare(title, t, reference, r)
        failures += verdict == 'different'
        print(f'{t[4:]} {name}: {verdict}' + (f' ({why})' if why else '') + (f'; unread {unread}' if unread else ''))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
