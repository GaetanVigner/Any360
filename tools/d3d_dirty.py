#!/usr/bin/env python3
"""The dirty bits a D3D runtime's setter marks, read from its instructions: which 64-bit words of the device (r3 at
entry) it reads, ORs constant bits into and writes back.

    python -I tools/d3d_dirty.py <title> <address> [...]

marks(asm) gives {device offset: bits}; None for a word ORed with bits the instructions do not give as constants
(a stage's bit, a register's): the setter marks that word with bits of its arguments. A word also written in other
ways (bits cleared) is left out of the constant marks and given as None.

groups(bodies) reads where a runtime keeps each group of dirty bits (GROUPS) from its flushes: the word each upload
takes its bits from and the bit of the group's first register. canonical(marks, map) renames a setter's marks by group
(group, bits from the group's lowest), the same for every build that marks the same state. Used by d3d_layout_map.py
(the layout's dirty_word / dirty_top) and native_recognise.py (a match marks the state its reference marks). Standard
library only.
"""
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MASK64 = (1 << 64) - 1
INS = re.compile(r'^(\S+)\s*(.*)$')
DISP = re.compile(r'^(-?\d+)\((r\d+)\)$')


# The dirty groups in D3dLayout's order (D3dDirtyGroup): name, the reference's word and top bit, how many bits, and the
# upload that takes them (the register number its r5 gives; 0: another call).
GROUPS = (('depth', 16, 11, 12, 8704), ('wrap', 16, 16, 5, 8576), ('shader', 16, 20, 4, 0),
          ('vgt', 16, 41, 21, 8448), ('surface', 16, 57, 16, 8192), ('stage', 24, 31, 32, 0),
          ('raster', 24, 54, 21, 8832), ('filter', 32, 37, 38, 8960), ('offset', 32, 45, 8, 9088),
          ('clip', 32, 54, 6, 0), ('constant', 32, 56, 1, 18688))
FETCH_UPLOAD = 18432          # the fetch constants sent as one upload
FLOAT_UPLOADS = (16384, 17408)  # the float constants' uploads, vertex then pixel


def rotl64(v, n):
    n &= 63
    return ((v << n) | (v >> (64 - n))) & MASK64 if n else v


def mask64(mb, me):
    """Bits mb..me (0 the highest), wrapping when mb > me."""
    if mb <= me:
        return (MASK64 >> mb) & (MASK64 << (63 - me)) & MASK64
    return (MASK64 >> mb) | ((MASK64 << (63 - me)) & MASK64)


def mask32(mb, me):
    full = 0xFFFFFFFF
    if mb <= me:
        return (full >> mb) & (full << (31 - me)) & full
    return (full >> mb) | ((full << (31 - me)) & full)


def sext(v, bits):
    v &= (1 << bits) - 1
    return (v - (1 << bits) if v >> (bits - 1) else v) & MASK64


def marks(asm):
    """{offset: bits or None} of the 64-bit device words the function ORs bits into."""
    # A register: an int (a constant), ('device', offset), ('word', offset, bits) (the device's word at offset with
    # `bits` ORed in, None once bits not constant were), or None (anything else).
    regs = {'r3': ('device', 0)}
    out = {}

    def value(op):
        return regs.get(op)

    for i, line in enumerate(asm):
        m = INS.match(line.strip())
        if not m:
            continue
        name, ops = m.group(1), [o.strip() for o in m.group(2).split(',')] if m.group(2) else []
        dest = ops[0] if ops and re.fullmatch(r'r\d+', ops[0]) else None
        if name in ('ld', 'std', 'ldu', 'stdu') and len(ops) == 2 and DISP.match(ops[1]):
            offset, base = int(DISP.match(ops[1]).group(1)), value(DISP.match(ops[1]).group(2))
            at = base[1] + offset if isinstance(base, tuple) and base[0] == 'device' else None
            if name.startswith('l'):
                regs[dest] = ('word', at, 0) if at is not None else None
            elif at is not None:
                v = value(ops[0])
                if isinstance(v, tuple) and v[0] == 'word' and v[1] == at:
                    if v[2] is None or out.get(at, 0) is None:
                        out[at] = None
                    elif v[2]:
                        out[at] = out.get(at, 0) | v[2]
            continue
        if name in ('bl', 'bctrl', 'bla'):
            if i == 1 and asm[0].startswith('mflr'):
                continue  # the prologue's register saves: the arguments stay
            for r in ['r%d' % i for i in range(0, 13)]:
                regs[r] = None
            continue
        if not dest or name.startswith(('st', 'cmp', 'tw', 'td', 'dcb', 'b', 'mt')):
            continue
        a = value(ops[1]) if len(ops) > 1 else None
        b = value(ops[2]) if len(ops) > 2 else None
        imm = int(ops[-1], 0) if len(ops) > 1 and re.fullmatch(r'-?(0x[0-9a-fA-F]+|\d+)', ops[-1]) else None
        r = None
        if name == 'li':
            r = sext(imm, 16)
        elif name == 'lis':
            r = sext((imm & 0xFFFF) << 16, 32)
        elif name == 'mr':
            r = a
        elif name in ('ori', 'oris'):
            bits = (imm & 0xFFFF) << (16 if name == 'oris' else 0)
            if isinstance(a, int):
                r = a | bits
            elif isinstance(a, tuple) and a[0] == 'word':
                r = ('word', a[1], None if a[2] is None else a[2] | bits)
            elif bits == 0:
                r = a
        elif name in ('or', 'or.'):
            if ops[1] == ops[2]:
                r = a
            elif isinstance(a, int) and isinstance(b, int):
                r = a | b
            else:
                word, other = (a, b) if isinstance(a, tuple) and a[0] == 'word' else (b, a)
                if isinstance(word, tuple) and word[0] == 'word' and not (isinstance(other, tuple) and other[0] == 'word'):
                    r = ('word', word[1], word[2] | other if isinstance(other, int) and word[2] is not None else None)
        elif name in ('addi', 'addis') and imm is not None:
            add = imm << (16 if name == 'addis' else 0)
            if isinstance(a, int):
                r = (a + add) & MASK64
            elif isinstance(a, tuple) and a[0] == 'device':
                r = ('device', a[1] + add)
        elif name in ('rldicr', 'rldicl') and isinstance(a, int):
            sh, edge = int(ops[2]), int(ops[3])
            r = rotl64(a, sh) & (mask64(0, edge) if name == 'rldicr' else mask64(edge, 63))
        elif name == 'sldi' and isinstance(a, int):
            r = (a << imm) & MASK64
        elif name == 'rlwinm' and isinstance(a, int):
            sh, mb, me = int(ops[2]), int(ops[3]), int(ops[4])
            low = a & 0xFFFFFFFF
            r = (((low << sh) | (low >> (32 - sh))) & 0xFFFFFFFF if sh else low) & mask32(mb, me)
        elif name in ('clrldi', 'clrlwi') and isinstance(a, int):
            r = a & (MASK64 >> imm if name == 'clrldi' else 0xFFFFFFFF >> imm)
        elif isinstance(value(dest), tuple) and value(dest)[0] == 'word' and name in ('rldimi', 'insrdi'):
            r = ('word', value(dest)[1], None)
        elif isinstance(a, tuple) and a[0] == 'word' and name != 'ld':
            r = ('word', a[1], None)
        regs[dest] = r
    return out


def _span(mask):
    """(top bit, width) of a run of ones, else None."""
    if not mask:
        return None
    top, low = mask.bit_length() - 1, (mask & -mask).bit_length() - 1
    return (top, top - low + 1) if mask == (((1 << (top - low + 1)) - 1) << low) else None


def flush_events(asm):
    """The calls of a function that take bits of a device's 64-bit word in r4: (r5 or None, r6's device offset or None,
    word offset, extract (top, width) or None for the whole word, the mask tested before the call or None, stored:
    another device word written between that test and the call)."""
    device, words, constants = {'r3': 0}, {}, {}
    r4 = r5 = r6 = test = None
    stored = False
    out = []
    for i, line in enumerate(asm):
        m = INS.match(line.strip())
        if not m:
            continue
        name, ops = m.group(1), [o.strip() for o in m.group(2).split(',')] if m.group(2) else []
        if name.startswith('b'):
            if name == 'bl':
                if r4 is not None:
                    out.append((r5, r6, r4[0], r4[1], test, stored))
                elif r5 == GROUPS[-1][4] and test:
                    out.append((r5, r6, test[0], None, test, stored))
                if i != 1:
                    for r in list(device):
                        if int(r[1:]) < 13:
                            del device[r]
                    for held in (words, constants):
                        for r in list(held):
                            if int(r[1:]) < 13:
                                del held[r]
                    if r4 is not None and r4[1] is None:
                        words['r3'] = r4[0]  # the state's flushes return the word as they leave it
                    r4 = r5 = r6 = test = None
                    stored = False
            continue
        if not ops:
            continue
        dest = ops[0]
        if name.startswith('st'):
            stored = stored or name == 'std'
            continue
        if name.startswith(('cmp', 'mt', 'tw', 'td', 'dc')) or not re.fullmatch(r'r\d+', dest):
            continue
        imm = int(ops[-1], 0) if len(ops) > 1 and re.fullmatch(r'-?(0x[0-9a-fA-F]+|\d+)', ops[-1]) else None
        source = ops[1] if len(ops) > 1 else None
        at = word = constant = extract = None
        d = DISP.match(source or '')
        if name == 'ld' and d and d.group(2) in device:
            word = device[d.group(2)] + int(d.group(1))
        elif name == 'mr':
            at, word, constant = device.get(source), words.get(source), constants.get(source)
        elif name == 'addi' and source in device:
            at = device[source] + imm
        elif name == 'li':
            constant = sext(imm, 16)
        elif name == 'lis':
            constant = sext((imm & 0xFFFF) << 16, 32)
        elif name in ('ori', 'oris') and source in constants:
            constant = constants[source] | (imm & 0xFFFF) << (16 if name == 'oris' else 0)
        elif name in ('rldicr', 'clrldi') and source in constants:
            constant = (rotl64(constants[source], int(ops[2])) & mask64(0, imm) if name == 'rldicr'
                        else constants[source] & (MASK64 >> imm))
        elif name in ('rldicr', 'clrldi', 'rlwinm', 'and') and (source in words or (name == 'and' and ops[2] in words)):
            of = source if source in words else ops[2]
            mask = None
            if name == 'rldicr':
                extract = (words[of], (63 - int(ops[2]), int(ops[3]) + 1))
                mask = rotl64(mask64(0, imm), 64 - int(ops[2])) if int(ops[2]) else mask64(0, imm)
            elif name == 'clrldi':
                mask = MASK64 >> imm
            elif name == 'rlwinm' and ops[2] == '0':
                mask = mask32(int(ops[3]), int(ops[4]))
            elif name == 'and':
                mask = constants.get(ops[2] if of == source else source)
            if dest != 'r4' and mask is not None:
                test, stored = (words[of], mask), False
        for held, v in ((device, at), (words, word), (constants, constant)):
            held.pop(dest, None)
            if v is not None:
                held[dest] = v
        if dest == 'r4':
            r4 = extract if extract else (word, None) if word is not None else None
        elif dest == 'r5':
            r5 = constant
        elif dest == 'r6':
            r6 = at
    return out


def groups(bodies):
    """({group: (word, top)}, {float upload: (word, constants' offset)}, {group: functions}) of a runtime, from its
    flushes: the functions that send five or more of the register groups. A group two flushes place differently, or
    of another width than the reference's, is left out."""
    by_upload = {g[4]: g for g in GROUPS if g[4]}
    names = {g[0]: g for g in GROUPS}
    seen, floats, where = {}, {}, {}
    for function, asm in bodies.items():
        if not any('8448' in x for x in asm):
            continue
        events = flush_events(asm)
        if len({e[0] for e in events if e[0] in by_upload and e[3]}) < 5:
            continue
        for upload, source, word, extract, test, stored in events:
            name = place = None
            if upload in FLOAT_UPLOADS and extract is None:
                floats.setdefault(upload, Counter())[(word, source)] += 1
                continue
            if upload == GROUPS[-1][4]:
                span = _span(test[1]) if test and test[0] == word else None
                if span and span[1] == 1:
                    name, place = 'constant', (word, span[0]) if not stored else None
            elif upload in by_upload:
                name = by_upload[upload][0]
                place = (word, extract[0]) if extract and extract[1] == names[name][3] else None
            elif extract and extract[1] == 32 and upload in (None, FETCH_UPLOAD):
                name, place = 'stage', (word, extract[0])
            elif extract and extract[1] == 6 and upload is None:
                name, place = 'clip', (word, extract[0])
            elif extract is None and upload is None and test and test[0] == word:
                span = _span(test[1])
                if span and span[1] == 4:
                    name, place = 'shader', (word, span[0])
            if name:
                seen.setdefault(name, Counter())[place] += 1
                where.setdefault(name, []).append(function)
    found = {name: next(iter(c)) for name, c in seen.items() if len(c) == 1 and next(iter(c)) is not None}
    return found, {u: next(iter(c)) for u, c in floats.items() if len(c) == 1}, where


REFERENCE = {g[0]: (g[1], g[2]) for g in GROUPS}


def canonical(found, placed=None):
    """marks() renamed by group: {(group, bits from the group's lowest)}, and ('arguments', None) for a word marked with
    bits that are not constant; None when a mark lies in no known group."""
    placed = REFERENCE if placed is None else placed
    out = set()
    for word, bits in found.items():
        here = [(n, placed[n][1], w) for n, _, _, w, _ in GROUPS if n in placed and placed[n][0] == word]
        if bits is None:
            out.add(('arguments', None))
            continue
        for name, top, width in here:
            low = top - width + 1
            part = (bits >> low) & ((1 << width) - 1)
            if part:
                out.add((name, part))
                bits &= ~(((1 << width) - 1) << low)
        if bits:
            return None
    return frozenset(out)


def canonical_text(found):
    return ' '.join(sorted(n if b is None else f'{n}:0x{b:X}' for n, b in found)) if found else '-'


def text(found):
    return ' '.join(f'+{o}:' + ('?' if b is None else f'0x{b:X}') for o, b in sorted(found.items())) or '-'


def main():
    sys.path.insert(0, str(ROOT / 'tools'))
    import d3d_layout_map
    bodies = d3d_layout_map.raw_bodies(sys.argv[1])
    for a in sys.argv[2:]:
        name = 'sub_%08X' % int(a, 16)
        print(a, text(marks(bodies[name])) if name in bodies else 'no such function')
    return 0


if __name__ == '__main__':
    sys.exit(main())
