#!/usr/bin/env python3
"""tools/ppc_translate.py's function discovery on a made-up image (PE headers, one executable section, `.pdata`): blocks
reached from the entry, words no branch reaches left out, a branch to another function's start kept as a tail call
(outside the function's range and inside it), a function bounded by its `.pdata` length, one without `.pdata` by its
code region, case blocks past `.pdata` taken in through a jump table, a table shorter than its bound check refused, a
function that saves or loads r1 off the stack (setjmp, longjmp) refused, a table without a bound check read up to its
first entry outside the function (an entry on a word 0 traps), and the translation of each. Exits 1 on a
failure.

  python -I tools/test_ppc_discover.py
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ppc_translate as t  # noqa: E402

FAILURES = []


def check(condition, what):
    if not condition:
        FAILURES.append(what)
        print(f'FAIL: {what}')


BASE = t.IMAGE_BASE
TEXT, PDATA, DATA = 0x1000, 0x3000, 0x4000
BLR, NOP = 0x4E800020, 0x60000000


def li(rd, value):
    return (14 << 26) | (rd << 21) | (value & 0xFFFF)


def cmplwi(cr, ra, value):
    return (10 << 26) | (cr << 23) | (ra << 16) | value


def bc(bo, bi, source, target):
    return (16 << 26) | (bo << 21) | (bi << 16) | ((target - source) & 0xFFFC)


def b(source, target):
    return (18 << 26) | ((target - source) & 0x3FFFFFC)


def image(functions, pdata, data):
    """A PE image at IMAGE_BASE: `.text` at TEXT holding functions ({address: words}), `.pdata` entries ({address:
    words}), data words at DATA ({address: words})."""
    size = 0x6000
    out = bytearray(size)
    out[0:2] = b'MZ'
    pe = 0x80
    struct.pack_into('<I', out, 0x3C, pe)
    out[pe:pe + 4] = b'PE\0\0'
    struct.pack_into('<HH', out, pe + 4, 0x1F2, 3)
    struct.pack_into('<H', out, pe + 20, 0)
    sections = ((b'.text', TEXT, 0x2000, 0x60000020), (b'.pdata', PDATA, 0x100, 0x40000040),
                (b'.data', DATA, 0x100, 0xC0000040))
    for n, (name, va, length, flags) in enumerate(sections):
        header = pe + 24 + 40 * n
        out[header:header + 8] = name.ljust(8, b'\0')
        struct.pack_into('<IIII', out, header + 8, length, va, length, va)
        struct.pack_into('<I', out, header + 36, flags)
    for address, words in functions.items():
        struct.pack_into(f'>{len(words)}I', out, address - BASE, *words)
    for n, (address, count) in enumerate(sorted(pdata.items())):
        struct.pack_into('>II', out, PDATA + 8 * n, address, count << 8)
    for address, words in data.items():
        struct.pack_into(f'>{len(words)}I', out, address - BASE, *words)
    return bytes(out)


F1, F2, F3, F4, F5 = BASE + 0x1000, BASE + 0x1100, BASE + 0x1200, BASE + 0x1300, BASE + 0x1400
F6, F8, F9, F10 = BASE + 0x1500, BASE + 0x1600, BASE + 0x1700, BASE + 0x1800
F7 = F6 + 12
TABLE, SHORT_TABLE, OPEN_TABLE = BASE + DATA, BASE + DATA + 0x40, BASE + DATA + 0x80


def addresses(start, count):
    return [start + 4 * n for n in range(count)]


def main():
    # F1: cmplwi; bgt +16 (to 0x10); li 1; blr; a word nothing reaches; li 2; blr. .pdata: 7 words.
    f1 = [cmplwi(6, 3, 1), bc(12, 25, F1 + 4, F1 + 20), li(3, 1), BLR, 0x12345678, li(3, 2), BLR]
    # F2: a jump table of 3 entries whose case blocks lie past its 10-word .pdata range (the last entry a shared blr).
    cases = F2 + 0x40
    f2 = [cmplwi(6, 3, 2), bc(12, 25, F2 + 4, F2 + 32), (15 << 26) | (12 << 21) | ((TABLE >> 16) & 0xFFFF),
          (14 << 26) | (12 << 21) | (12 << 16) | (TABLE & 0xFFFF), 0x5460103A, 0x7C0C002E, 0x7C0903A6, t.BCTR,
          li(3, -1), BLR] + [NOP] * 6 + [li(3, 10), BLR, li(3, 11), BLR]
    # F3: no .pdata; li; blr, then two null words end its code region.
    f3 = [li(3, 7), BLR, 0, 0]
    # F4: cmplwi; beq F3 (a tail call to another function's start); blr.
    f4 = [cmplwi(0, 3, 0), bc(12, 2, F4 + 4, F3), BLR]
    # F5: F2's code with a table of 2 entries behind a bound check of 3.
    shorter = SHORT_TABLE
    f5 = list(f2[:10])
    f5[2] = (15 << 26) | (12 << 21) | ((shorter >> 16) & 0xFFFF)
    f5[3] = (14 << 26) | (12 << 21) | (12 << 16) | (shorter & 0xFFFF)
    # F6 (.pdata 5 words): cmplwi; beq F7; blr, F7 (a function of its own) inside F6's range: li; blr.
    f6 = [cmplwi(0, 3, 0), bc(12, 2, F6 + 4, F7), BLR, li(3, 5), BLR]
    # F8 (.pdata 2 words): li; b +8 past its .pdata end, then li; blr in the same code region.
    f8 = [li(3, 1), b(F8 + 4, F8 + 12), li(3, 2), li(3, 3), BLR]
    # F9: b over two words nothing reaches; li; blr.
    f9 = [b(F9, F9 + 12), li(3, 9), BLR, li(3, 1), BLR]
    # F10 (.pdata 11 words): a jump table without a bound check (two cases, an entry on a word 0, then an entry past
    # the function's end), li; blr twice, a word 0, li; blr past the end.
    f10 = [(15 << 26) | (12 << 21) | ((OPEN_TABLE >> 16) & 0xFFFF),
           (14 << 26) | (12 << 21) | (12 << 16) | (OPEN_TABLE & 0xFFFF), 0x5460103A, 0x7C0C002E, 0x7C0903A6, t.BCTR,
           li(3, 1), BLR, li(3, 2), BLR, 0, li(3, 3), BLR]
    img = image({F1: f1, F2: f2, F3: f3, F4: f4, F5: f5, F6: f6, F8: f8, F9: f9, F10: f10},
                {F1: 7, F2: 10, F4: 3, F5: 10, F6: 5, F7: 2, F8: 2, F9: 5, F10: 11},
                {TABLE: [cases, cases + 8, cases + 12], SHORT_TABLE: [F5 + 32, F5 + 32, 0x00000003],
                 OPEN_TABLE: [F10 + 24, F10 + 32, F10 + 40, F10 + 44, F10 + 24]})
    starts = {F1: 7, F2: 10, F3: 2, F4: 3, F5: 10, F6: 5, F7: 2, F8: 2, F9: 5, F10: 11}

    found = t.discover(img, starts, F1)
    check(found == [a for a in addresses(F1, 7) if a != F1 + 16], f'F1 blocks: {[hex(a) for a in found]}')
    found = t.discover(img, starts, F2)
    check(found == addresses(F2, 10) + addresses(cases, 4),
          f'F2 blocks with its case blocks: {[hex(a) for a in found]}')
    # F2 with a bcctr that branches always under another BI and an ignored BO bit (0x4EA10420): still its jump table.
    other = image({F2: f2[:7] + [0x4EA10420] + f2[8:]}, {F2: 10}, {TABLE: [cases, cases + 8, cases + 12]})
    found = t.discover(other, starts, F2)
    check(found == addresses(F2, 10) + addresses(cases, 4) and t.decode_at(other, found)[7].table,
          f'F2 with another bctr word: {[hex(a) for a in found]}')
    found = t.discover(img, starts, F3)
    check(found == addresses(F3, 2), f'F3 bounded by its code region: {[hex(a) for a in found]}')
    found = t.discover(img, starts, F4)
    check(found == addresses(F4, 3), f'F4 without F3: {[hex(a) for a in found]}')
    found = t.discover(img, starts, F6)
    check(found == addresses(F6, 3), f'F6 without F7, another function inside its range: {[hex(a) for a in found]}')
    found = t.discover(img, starts, F8)
    check(found == addresses(F8, 2), f'F8 bounded by its .pdata length: {[hex(a) for a in found]}')
    found = t.discover(img, starts, F9)
    check(found == [F9, F9 + 12, F9 + 16], f'F9 without the words its b jumps over: {[hex(a) for a in found]}')
    check(t.jump_table(img, BASE, F10 + 20, F10) == (3, [F10 + 24, F10 + 32, 0]),
          'F10: a table without a bound check read up to an entry past the function, a word 0 a trap entry')
    found = t.discover(img, starts, F10)
    check(found == addresses(F10, 10), f'F10 blocks: {[hex(a) for a in found]}')
    try:
        t.discover(img, starts, F5)
        check(False, 'F5: a table shorter than its bound check is refused')
    except t.Unsupported as e:
        check('shorter than its bound check' in str(e), f'F5 refused for its table: {e}')

    done, order = set(), []
    for root in (F1, F2, F4, F10):
        t.translate_tree(img, starts, root, done, order, False)
    bodies = {a: '\n'.join(body) for a, body in order}
    check(F1 + 16 not in [i.address for i in t.decode_at(img, t.discover(img, starts, F1))], 'F1: the word left out')
    check('loc_82001014:' in bodies.get(F1, ''), 'F1: the branch target is a label')
    check(all(f'case {n}: goto loc_{target:08X};' in bodies.get(F2, '')
              for n, target in enumerate((cases, cases + 8, cases + 12))),
          'F2: the switch reaches its case blocks')
    check(f'{{ sub_{F3:08X}(ctx, base); return; }}' in bodies.get(F4, ''), 'F4: the branch to F3 is a tail call')
    check(F3 in bodies, 'F3 translated as F4\'s callee')
    check('case 2: __builtin_trap();' in bodies.get(F10, '') and 'case 3' not in bodies.get(F10, ''),
          'F10: the entry on a word 0 traps, the switch ends before the entry past the function')

    for word, what in ((0x90230000, 'stw r1,0(r3)'), (0x80230000, 'lwz r1,0(r3)')):
        jump = image({F1: [word, BLR]}, {F1: 2}, {})
        try:
            t.translate_tree(jump, {F1: 2}, F1, set(), [], False)
            check(False, f'a function with {what} (setjmp / longjmp) is refused')
        except t.Unsupported as e:
            check('setjmp' in str(e), f'{what} refused as setjmp / longjmp: {e}')

    open_end = image({F1: [li(3, 1), li(3, 2)]}, {F1: 2}, {})
    try:
        t.translate_tree(open_end, {F1: 2}, F1, set(), [], False)
        check(False, 'a function whose last block has no end is refused')
    except t.Unsupported as e:
        check('falls off' in str(e), f'refused for falling off its end: {e}')

    callee = F1 + 0x40
    ends_in_call = image({F1: [li(3, 1), (18 << 26) | ((callee - (F1 + 4)) & 0x3FFFFFC) | 1], callee: [li(3, 5), BLR]},
                         {F1: 2, callee: 2}, {})
    order = []
    t.translate_tree(ends_in_call, {F1: 2, callee: 2}, F1, set(), order, False)
    body = dict(order).get(F1, [])
    check(body[-3:] == [f'  ctx.lr = 0x{F1 + 8:X};', f'  sub_{callee:08X}(ctx, base);', '}'],
          f'a function whose last block ends in a call ends after it: {body[-3:]}')

    call = (18 << 26) | ((callee - (F1 + 4)) & 0x3FFFFFC) | 1
    gap_after_call = image({F1: [bc(12, 2, F1, F1 + 12), call, 0, li(3, 2), BLR], callee: [li(3, 5), BLR]},
                           {F1: 5, callee: 2}, {})
    try:
        t.translate_tree(gap_after_call, {F1: 5, callee: 2}, F1, set(), [], False)
        check(False, 'a block that ends in a call before words no block reaches is refused')
    except t.Unsupported as e:
        check('falls off a block' in str(e), f'refused for falling off a block: {e}')

    null_after_call = image({F1: [(18 << 26) | ((callee - F1) & 0x3FFFFFC) | 1, 0, li(3, 2)], callee: [li(3, 5), BLR]},
                            {F1: 3, callee: 2}, {})
    found = t.discover(null_after_call, {F1: 3, callee: 2}, F1)
    check(found == [F1], f'a block stops before a word 0: {[hex(a) for a in found]}')

    print(f'test_ppc_discover: {len(FAILURES)} failing checks')
    return 1 if FAILURES else 0


if __name__ == '__main__':
    sys.exit(main())
