"""Integer compares and the condition register's logic."""
from ppc.common import CR_BITS, s16

CR_LOGIC = {257: '{a} & {b}', 129: '{a} & !{b}', 289: '!({a} ^ {b})', 225: '!({a} & {b})', 33: '!({a} | {b})',
            449: '{a} | {b}', 417: '{a} | !{b}', 193: '{a} ^ {b}'}


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    if op == 19 and (w >> 1) & 0x3FF in CR_LOGIC and not rc:
        a, b = f'ctx.cr{ra >> 2}.{CR_BITS[ra & 3]}', f'ctx.cr{rb >> 2}.{CR_BITS[rb & 3]}'
        return [f'ctx.cr{rd >> 2}.{CR_BITS[rd & 3]} = {CR_LOGIC[(w >> 1) & 0x3FF].format(a=a, b=b)};']
    if op in (10, 11):
        crf, wide = (w >> 23) & 7, (w >> 21) & 1
        if op == 11:
            t, v, k = ('int64_t', f'ctx.r{ra}.s64', s16(imm)) if wide else ('int32_t', f'ctx.r{ra}.s32', s16(imm))
        else:
            t, v, k = ('uint64_t', f'ctx.r{ra}.u64', imm) if wide else ('uint32_t', f'ctx.r{ra}.u32', imm)
        return [f'ctx.cr{crf}.compare<{t}>({v}, {k}, ctx.xer);']
    if op == 31:
        xo = (w >> 1) & 0x3FF
        if xo in (0, 32):
            crf, wide = (w >> 23) & 7, (w >> 21) & 1
            kind = 's' if xo == 0 else 'u'
            t = {('s', 0): 'int32_t', ('s', 1): 'int64_t', ('u', 0): 'uint32_t', ('u', 1): 'uint64_t'}[(kind, wide)]
            field = f'{kind}{64 if wide else 32}'
            return [f'ctx.cr{crf}.compare<{t}>(ctx.r{ra}.{field}, ctx.r{rb}.{field}, ctx.xer);']
    return None
