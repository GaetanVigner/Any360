"""Branches, calls, returns and traps."""
from ppc.common import BCTR, CR_BITS, Unsupported, s14, s16, s26


def trap(to, a_signed, a_unsigned, b_signed, b_unsigned):
    """A trap's statements: ANY360_CPU_TRAP(ctx, base, 0) under the TO field's conditions (signed <, >, ==, unsigned
    <, >), none for TO 0, unconditional for TO 31."""
    if to == 0:
        return []
    if to == 31:
        return ['ANY360_CPU_TRAP(ctx, base, 0);']
    terms = [f'{a} {op} {b}' for bit, a, op, b in (
        (16, a_signed, '<', b_signed), (8, a_signed, '>', b_signed), (4, a_signed, '==', b_signed),
        (2, a_unsigned, '<', b_unsigned), (1, a_unsigned, '>', b_unsigned)) if to & bit]
    return [f'if ({" || ".join(terms)}) ANY360_CPU_TRAP(ctx, base, 0);']


def branch_condition(bo, bi):
    """The statements before the branch (the count register's decrement) and its condition as C++, None for an
    unconditional branch. The count register is tested on its low word, as in the titles' 32-bit mode."""
    parts, decrement = [], []
    if not bo & 0x4:
        decrement.append('--ctx.ctr.u64;')
        parts.append(f'ctx.ctr.u32 {"==" if bo & 0x2 else "!="} 0')
    if not bo & 0x10:
        bit = f'ctx.cr{bi >> 2}.{CR_BITS[bi & 3]}'
        parts.append(bit if bo & 0x8 else f'!{bit}')
    return decrement, ' && '.join(parts) if parts else None


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    a = instr.address
    if op == 3:
        to, k = rd, s16(imm)
        if to == 31 and ra == 0:
            return [f'ANY360_CPU_TRAP(ctx, base, {k & 0xFFFF});']
        return trap(to, f'ctx.r{ra}.s32', f'ctx.r{ra}.u32', f'{k}', f'{k & 0xFFFFFFFF}u')
    if op == 2:
        k = s16(imm)
        return trap(rd, f'ctx.r{ra}.s64', f'ctx.r{ra}.u64', f'{k}ll', f'{k & 0xFFFFFFFFFFFFFFFF}ull')
    if op == 31:
        xo = (w >> 1) & 0x3FF
        if xo in (4, 68):
            wide = 64 if xo == 68 else 32
            return trap(rd, f'ctx.r{ra}.s{wide}', f'ctx.r{ra}.u{wide}', f'ctx.r{rb}.s{wide}', f'ctx.r{rb}.u{wide}')
    if op == 18:
        target = (s26(w) if w & 2 else a + s26(w)) & 0xFFFFFFFF
        instr.target = target
        if w & 1:
            instr.call = True
            return [f'ctx.lr = 0x{a + 4:X};', f'sub_{target:08X}(ctx, base);']
        instr.ends = True
        return [f'goto loc_{target:08X};']
    if op == 16:
        bo, bi = rd, ra
        if w & 3:
            raise Unsupported('bc with link or absolute')
        target = (a + s14(w)) & 0xFFFFFFFF
        instr.target = target
        decrement, condition = branch_condition(bo, bi)
        if condition is None:
            instr.ends = True
            return [f'goto loc_{target:08X};']
        return decrement + [f'if ({condition}) goto loc_{target:08X};']
    if w == 0x4E800421:
        instr.indirect = True
        return [f'ctx.lr = 0x{a + 4:X};', 'ANY360_CPU_CALL_INDIRECT(ctx, base, ctx.ctr.u32);']
    if w == BCTR:
        instr.ends = True
        return ['ANY360_CPU_CALL_INDIRECT(ctx, base, ctx.ctr.u32);', 'return;']
    if op == 19 and (w >> 1) & 0x3FF == 528 and not w & 1 and rd & 0x4:
        _, condition = branch_condition(rd, ra)
        if condition is None:
            raise Unsupported('bcctr with BO 20 other than bctr')
        return [f'if ({condition}) {{ ANY360_CPU_CALL_INDIRECT(ctx, base, ctx.ctr.u32); return; }}']
    if w == 0x4E800021:
        instr.indirect = True
        return ['{ const uint32_t target = uint32_t(ctx.lr);', f'ctx.lr = 0x{a + 4:X};',
                'ANY360_CPU_CALL_INDIRECT(ctx, base, target); }']
    if op == 19 and (w >> 1) & 0x3FF == 16 and not w & 1:
        decrement, condition = branch_condition(rd, ra)
        if condition is None:
            instr.ends = True
            return ['return;']
        return decrement + [f'if ({condition}) return;']
    return None
