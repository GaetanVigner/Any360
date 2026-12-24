#!/usr/bin/env python3
"""tools/ppc_translate.py's translate_tree on a made-up image: a call cycle whose member fails on another callee drops
every function of the cycle translated meanwhile, and keeps a callee outside the cycle; a cycle with no failure is
translated whole; with a bind list, a callee outside it is called as the title's own function and not translated; a
branch to an import thunk from a function with no .pdata length is a tail call, not more of its body.
Exits 1 on a failure.

  python -I tools/test_ppc_translate.py
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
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


def main():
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
        t.KEEP_GLOBAL_LOCK = keep
        order = []
        t.translate_tree(image, sizes, a, set(), order, False)
        body = chr(10).join(order[0][1]) if order else ''
        if keep:
            check(fence in body and 'ANY360_CPU_ENTER_GLOBAL_LOCK()' in body and 'ANY360_CPU_LEAVE_GLOBAL_LOCK()' in body,
                  'a section with the lock kept: its lock calls and fences')
        else:
            check('ANY360_CPU_GLOBAL_LOCK_STATE()' in body and fence not in body and 'GLOBAL_LOCK()' not in body,
                  'a reservation section: no lock, no fence')
            check(body.count('ctx.msr =') == 2, 'a reservation section: both mtmsrd still update the msr')
    t.KEEP_GLOBAL_LOCK = False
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
