#!/usr/bin/env python3
"""tools/ppc_translate.py's translate_tree on a made-up image: a call cycle whose member fails on another callee drops
every function of the cycle translated meanwhile, and keeps a callee outside the cycle; a cycle with no failure is
translated whole; with a bind list, a callee outside it is called as the title's own function and not translated; a
branch to an import thunk from a function with no .pdata length is a tail call, not more of its body.
Exits 1 on a failure.

  python -I tools/test_ppc_translate.py
"""
import contextlib
import io
import json
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ppc_bind  # noqa: E402
import ppc_translate as t  # noqa: E402

BLR = 0x4E800020
FAILURES = []


def check(condition, what):
    if not condition:
        FAILURES.append(what)
        print(f'FAILED {what}')


def bl(at, target):
    return 0x48000001 | ((target - at) & 0x3FFFFFC)


def image_of(functions):
    """functions: {address: [words, with ('bl', target) for a call]} -> image bytes from IMAGE_BASE, sizes."""
    top = max(a + 4 * len(w) for a, w in functions.items())
    words = [0] * ((top - t.IMAGE_BASE) // 4)
    sizes = {}
    for a, body in functions.items():
        sizes[a] = len(body)
        for k, w in enumerate(body):
            at = a + 4 * k
            words[(at - t.IMAGE_BASE) // 4] = bl(at, w[1]) if isinstance(w, tuple) else w
    return struct.pack(f'>{len(words)}I', *words), sizes


def with_sections(code, data):
    """A PE image of two sections, one executable, as the loader lays it out."""
    out = bytearray(0x3000)
    out[:2] = b'MZ'
    struct.pack_into('<I', out, 0x3C, 0x80)
    out[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<H', out, 0x86, 2)
    for k, (at, words, flags) in enumerate(((0x1000, code, 0x60000020), (0x2000, data, 0x40000040))):
        struct.pack_into('<8x2I20xI', out, 0x98 + 40 * k, 4 * len(words), at, flags)
        struct.pack_into(f'>{len(words)}I', out, at, *words)
    return bytes(out)


def byte_count():
    """mtxer keeps XER's byte count unless the whole title was given and none of its code reads it."""
    from ppc.instruction import Instruction

    mtxer, mfxer, lswx, stswx = 0x7C6103A6, 0x7C6102A6, 0x7C84342A, 0x7C84352A
    a, reads, keeps = t.IMAGE_BASE, t.status_string.title_reads_byte_count, t.common

    def statements(word):
        return chr(10).join(Instruction(a, word).code)

    for name, word in (('lswx', lswx), ('stswx', stswx), ('mfxer', mfxer), ('mfxer with bit 31', mfxer | 1)):
        check(reads([with_sections([mtxer, word], [])]), f'{name} in an executable section is a reader')
    check(not reads([with_sections([mtxer, BLR], [lswx, mfxer])]), 'words of a data section are not')
    check(reads([with_sections([mtxer], []), with_sections([lswx], [])]), 'a reader in another module counts')
    check(reads([image_of({a: [mtxer], a + 0x100: [lswx]})[0]]), 'with no header the whole image is looked at')

    kept = [statements(mtxer), statements(mfxer)]
    keeps.REFERENCE_RULES = True
    reference = [statements(mtxer), statements(mfxer)]
    check('t_xer_byte_count' not in ''.join(reference), "never under ReXGlue's rules")
    keeps.REFERENCE_RULES, keeps.KEEP_BYTE_COUNT = False, False
    check(statements(mtxer) == reference[0], "not kept: mtxer is ReXGlue's rules' statements")
    for name, word in (('lswx', lswx), ('stswx', stswx), ('mfxer', mfxer)):
        try:
            statements(word)
            check(False, f'{name} translates although the count was found unread')
        except SystemExit:
            pass
    keeps.KEEP_BYTE_COUNT = True
    check('t_xer_byte_count = ' in kept[0] and kept[0].startswith(reference[0]), 'kept: the same statements and the store')

    with tempfile.TemporaryDirectory() as folder:
        at = Path(folder)
        image, sizes = image_of({a: [mtxer, BLR]})
        (at / 'image.bin').write_bytes(image)
        (at / 'other.bin').write_bytes(with_sections([lswx], []))
        (at / 'functions.json').write_text(json.dumps({'rows': [[f'{a:08X}', sizes[a]]]}))
        common_args = ['--image', str(at / 'image.bin'), '--functions', str(at / 'functions.json'), '--root', f'{a:08X}']
        for name, extra, stored in (('not seen whole', [], True), ('seen whole', ['--whole-title'], False),
                                    ('seen whole with a module that reads it',
                                     ['--whole-title', '--module', str(at / 'other.bin')], True)):
            saved = sys.argv
            sys.argv = ['ppc_translate', *common_args, '--namespace', 'n', '--out', str(at / 'out.h'), *extra]
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    t.main()
            finally:
                sys.argv = saved
            out = (at / 'out.h').read_text(encoding='utf-8')
            check(('t_xer_byte_count = ' in out) == stored, f'a title {name}: the count stored is {stored}')

        (at / 'titles' / 'x').mkdir(parents=True)
        (at / 'docs' / 'data').mkdir(parents=True)
        (at / 'docs' / 'data' / 'functions-x.json').write_text((at / 'functions.json').read_text())
        (at / 'list.txt').write_text(f'{a:08X}\n')
        main_module = {'file': 'default.xex', 'image': str(at / 'image.bin')}
        reader = {'file': 'other.dll', 'image': str(at / 'other.bin')}
        for name, listed, stored in (
                ('with no module list', None, True),
                ('whose list is complete', {'complete': True, 'modules': [main_module]}, False),
                ('whose list is complete and has a reader', {'complete': True, 'modules': [main_module, reader]}, True),
                ('whose list is not complete', {'complete': False, 'modules': [main_module]}, True),
                ('with a module without an image',
                 {'complete': True, 'modules': [main_module, {'file': 'mp.xex', 'image': None}]}, True),
                ('with a listed image that is absent',
                 {'complete': True, 'modules': [main_module, {'file': 'gone.dll', 'image': str(at / 'gone.bin')}]}, True),
                ('with an empty list', {'complete': True, 'modules': []}, True)):
            pipeline = {'image': str(at / 'image.bin'), 'xex': 'none'}
            if listed is not None:
                pipeline['code_modules'] = listed
            (at / 'titles' / 'x' / 'pipeline.json').write_text(json.dumps(pipeline))
            saved = sys.argv, ppc_bind.ROOT, t.import_libraries
            ppc_bind.ROOT, t.import_libraries = at, lambda xex: ()
            sys.argv = ['ppc_bind', '--title', 'x', '--list', str(at / 'list.txt'), '--pch', 'p.h', '--out',
                        str(at / 'bind')]
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    ppc_bind.main()
            finally:
                sys.argv, ppc_bind.ROOT, t.import_libraries = saved
            bound = ''.join(f.read_text(encoding='utf-8') for f in (at / 'bind').iterdir() if f.is_file())
            check('ctx.xer' in bound and ('t_xer_byte_count = ' in bound) == stored,
                  f'ppc_bind on a title {name}: the count stored is {stored}')
    keeps.KEEP_BYTE_COUNT = True


def saturation():
    """fctid / fctidz saturate from 2^63 on the console; ReXGlue only above it."""
    from ppc.instruction import Instruction

    for word in (0xFC000E5C, 0xFC000E5E):
        for reference, compare in ((False, '>= double(LLONG_MAX)'), (True, '> double(LLONG_MAX)')):
            t.common.REFERENCE_RULES = reference
            check(compare in chr(10).join(Instruction(t.IMAGE_BASE, word).code),
                  f'{word:08X} compares with {compare} when REFERENCE_RULES is {reference}')
    t.common.REFERENCE_RULES = False


def fpscr_moves():
    """mffs and mtfsf keep ReXGlue's statements under REFERENCE_RULES; the kept FPSCR bits otherwise."""
    from ppc.instruction import Instruction

    def statements(word):
        return chr(10).join(Instruction(t.IMAGE_BASE, word).code)

    for word, reference in ((0xFC00048E, 'ctx.f0.u64 = ctx.fpscr.loadFromHost();'),
                            (0xFDFE0D8E, 'ctx.fpscr.storeFromGuest(ctx.f1.u32);'),
                            (0xFC020D8E, 'ctx.fpscr.storeFromGuest((ctx.fpscr.loadFromHost() & 0x0FFFFFFFu) | '
                                         '(ctx.f1.u32 & 0xF0000000u));')):
        t.common.REFERENCE_RULES = True
        check(statements(word) == reference, f"{word:08X} is ReXGlue's statement under REFERENCE_RULES")
        t.common.REFERENCE_RULES = False
        check('ppc_status::' in statements(word), f'{word:08X} reads or writes the kept bits')


def main():
    byte_count()
    fpscr_moves()
    saturation()
    a, b, c, missing = t.IMAGE_BASE, t.IMAGE_BASE + 0x100, t.IMAGE_BASE + 0x200, t.IMAGE_BASE + 0x300
    # A calls C (a leaf), then B, then an address no function starts at; B calls A.
    image, sizes = image_of({a: [('bl', c), ('bl', b), ('bl', missing), BLR], b: [('bl', a), BLR], c: [BLR]})
    done, order = set(), []
    try:
        t.translate_tree(image, sizes, a, done, order, False)
        check(False, 'A translates although it calls an address no function starts at')
    except t.Unsupported:
        pass
    check([f for f, _ in order] == [c], f'after A fails, only C is kept (order {[hex(f) for f, _ in order]})')
    check(done == {c}, f'after A fails, done holds only C ({sorted(hex(f) for f in done)})')
    # B as a root: it needs A, which still fails.
    try:
        t.translate_tree(image, sizes, b, done, order, False)
        check(False, 'B translates although A fails')
    except t.Unsupported:
        pass
    check(b not in done and a not in done, 'B and A stay out once A fails')
    # The same cycle without the failing call: A and B both translated, each body calling the other.
    image, sizes = image_of({a: [('bl', c), ('bl', b), BLR], b: [('bl', a), BLR], c: [BLR]})
    done, order = set(), []
    t.translate_tree(image, sizes, a, done, order, False)
    check(sorted(f for f, _ in order) == [a, b, c], 'the cycle without a failure translates A, B and C')
    # A bind list of A and B: C, outside it, is the title's own function, called and not translated.
    done, order = set(), []
    t.translate_tree(image, sizes, a, done, order, False, bound={a, b})
    bodies = {f: chr(10).join(body) for f, body in order}
    check(sorted(bodies) == [a, b], f'with the bind list A, B: A and B translated ({sorted(hex(f) for f in bodies)})')
    check(f'ANY360_CPU_CALL_EXTERNAL(ctx, base, {c:08X})' in bodies.get(a, '') and f'sub_{b:08X}(ctx, base)' in bodies.get(a, ''),
          'A calls C as an external function and B as its translation')
    # An external callee that is no function start makes the function unbindable.
    image, sizes = image_of({a: [('bl', missing), BLR]})
    try:
        t.translate_tree(image, sizes, a, set(), [], False, bound={a})
        check(False, 'A binds although it calls an address no function starts at')
    except t.Unsupported:
        pass
    # A section holding only a reservation (mfmsr r12; mtmsrd r13,1; lwarx; addi; stwcx.; mtmsrd r12,1; bne back):
    # without the lock and without fences; with the lock kept, the lock calls and their fences.
    section = [0x7D8000A6, 0x7DA10164, 0x7D601828, 0x396B0001, 0x7D60192D, 0x7D810164, 0x4082FFE8, BLR]
    image, sizes = image_of({a: section})
    fence = 'std::atomic_thread_fence(std::memory_order_seq_cst);'
    for keep in (False, True):
        t.flow.KEEP_GLOBAL_LOCK = keep
        order = []
        t.translate_tree(image, sizes, a, set(), order, False)
        body = chr(10).join(order[0][1]) if order else ''
        if keep:
            check(fence in body and 'ANY360_CPU_ENTER_GLOBAL_LOCK()' in body and 'ANY360_CPU_LEAVE_GLOBAL_LOCK()' in body,
                  'a section with the lock kept: its lock calls and fences')
        else:
            check('ctx.msr & 0x8000' in body and fence not in body and 'GLOBAL_LOCK()' not in body,
                  'a reservation section: no lock, no fence')
            check(body.count('ctx.msr =') == 2, 'a reservation section: both mtmsrd still update the msr')
    t.flow.KEEP_GLOBAL_LOCK = False
    # A function with no .pdata length whose only instruction branches (b) to an import thunk: the thunk's words are
    # not its body, the branch is a tail call to the import.
    thunk = a + 0x10
    image, sizes = image_of({a: [0x48000000 | (thunk - a)], thunk: [0x01010001, 0x02010001, 0x7D6903A6, 0x4E800420]})
    check(t.import_thunk(image, thunk) and not t.import_thunk(image, a), 'the thunk is an import thunk, A is not')
    check(t.discover(image, {a: 1}, a) == [a], f'A ends at its branch to the thunk ({[hex(x) for x in t.discover(image, {a: 1}, a)]})')
    order = []
    t.translate_tree(image, {a: 1}, a, set(), order, False, ('xboxkrnl', 'xam'))
    check('ANY360_CPU_CALL_IMPORT(ctx, base, xam, 1); return;' in chr(10).join(order[0][1]) if order else False,
          'A tail-calls the import')
    print(f'test_ppc_translate: {len(FAILURES)} failing checks')
    return 1 if FAILURES else 0


if __name__ == '__main__':
    sys.exit(main())
