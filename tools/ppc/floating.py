"""Floating-point instructions: loads and stores, arithmetic, conversions, estimates, the compare and the rounding
mode's moves (mffs, mtfsf). Where ReXGlue's result is not the console's, the statement calls any360/xdk/ppc_console.h
(CONSOLE), unless common.REFERENCE_RULES."""
from ppc import common
from ppc.common import Unsupported, ea, eax, s16, update

STATUS = 'any360::xdk::ppc_status'

# (primary opcode, extended opcode): the function of any360/xdk/ppc_console.h and its operands.
CONSOLE = {
    (63, 21): ('Fadd', 'ab'), (63, 20): ('Fsub', 'ab'), (63, 25): ('Fmul', 'ac'), (63, 18): ('Fdiv', 'ab'),
    (63, 22): ('Fsqrt', 'b'), (63, 26): ('Frsqrte', 'b'), (63, 29): ('Fmadd', 'acb'), (63, 28): ('Fmsub', 'acb'),
    (63, 31): ('Fnmadd', 'acb'), (63, 30): ('Fnmsub', 'acb'),
    (59, 21): ('Fadds', 'ab'), (59, 20): ('Fsubs', 'ab'), (59, 25): ('Fmuls', 'ac'), (59, 18): ('Fdivs', 'ab'),
    (59, 22): ('Fsqrts', 'b'), (59, 29): ('Fmadds', 'acb'), (59, 28): ('Fmsubs', 'acb'), (59, 31): ('Fnmadds', 'acb'),
    (59, 30): ('Fnmsubs', 'acb')}
SINGLE = {18: '/', 20: '-', 21: '+'}
DOUBLE = {18: '/', 20: '-', 21: '+'}
FLOAT_UPDATES = {49: 'ctx.f{f}.f64 = double(std::bit_cast<float>(Load32(base, {ea})));',
                 51: 'ctx.f{f}.u64 = Load64(base, {ea});',
                 53: 'Store32(base, {ea}, {single});',
                 55: 'Store64(base, {ea}, ctx.f{f}.u64);'}
X_FLOAT = {599: FLOAT_UPDATES[51], 727: FLOAT_UPDATES[55], 983: 'Store32(base, {ea}, ctx.f{f}.u32);'}
X_FLOAT_UPDATES = {567: FLOAT_UPDATES[49], 631: FLOAT_UPDATES[51], 695: FLOAT_UPDATES[53], 759: FLOAT_UPDATES[55]}
FLOAT_CONVERT = {
    14: 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x80000000U) : (ctx.f{b}.f64 >= double(INT_MAX)) ? INT_MAX : '
        '_mm_cvtsd_si32(_mm_load_sd(&ctx.f{b}.f64));',
    15: 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x80000000U) : (ctx.f{b}.f64 >= double(INT_MAX)) ? INT_MAX : '
        '_mm_cvttsd_si32(_mm_load_sd(&ctx.f{b}.f64));',
    814: 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x8000000000000000ULL) : (ctx.f{b}.f64 >= double(LLONG_MAX)) ? '
         'LLONG_MAX : _mm_cvtsd_si64(_mm_load_sd(&ctx.f{b}.f64));',
    815: 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x8000000000000000ULL) : (ctx.f{b}.f64 >= double(LLONG_MAX)) ? '
         'LLONG_MAX : _mm_cvttsd_si64(_mm_load_sd(&ctx.f{b}.f64));',
    846: 'ctx.f{d}.f64 = double(ctx.f{b}.s64);'}


def stored_single(f):
    """The word stfs stores of register f."""
    if common.REFERENCE_RULES:
        return f'std::bit_cast<uint32_t>(float(ctx.f{f}.f64))'
    return f'console::StoredSingle(ctx.f{f}.f64)'


def console(instr):
    """The statement of an operation of CONSOLE, None for any other word."""
    w, op, rd, ra, rb, _, rc = instr.fields
    frc = (w >> 6) & 31
    name, operands = CONSOLE.get((op, (w >> 1) & 31), (None, ''))
    unused = (0 if 'a' in operands else ra) | (0 if 'b' in operands else rb) | (0 if 'c' in operands else frc)
    if name is None or rc or unused or common.REFERENCE_RULES:
        return None
    instr.fpu = True
    fields = {'a': ra, 'b': rb, 'c': frc}
    return [f'ctx.f{rd}.f64 = console::{name}({", ".join(f"ctx.f{fields[o]}.f64" for o in operands)});']


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    code = console(instr)
    if code is not None:
        return code
    if op in FLOAT_UPDATES:
        instr.fpu = True
        return update(ra, rd, ea(ra, s16(imm)), FLOAT_UPDATES[op].format(f=rd, ea='ea', single=stored_single(rd)), False)
    if op == 63 and (w >> 1) & 0x3FF == 583 and not rc and not w & 0x001FF800:
        if common.REFERENCE_RULES:
            return [f'ctx.f{rd}.u64 = ctx.fpscr.loadFromHost();']
        return [f'ctx.f{rd}.u64 = {STATUS}::ReadFpscr(ctx.fpscr.loadFromHost());']
    if op == 63 and (w >> 1) & 0x3FF == 711 and not rc and not w & 0x02010000:
        fields = (w >> 17) & 0xFF
        if fields == 0xFF:
            if common.REFERENCE_RULES:
                return [f'ctx.fpscr.storeFromGuest(ctx.f{rb}.u32);']
            return [f'ctx.fpscr.storeFromGuest({STATUS}::WriteFpscr(0u, ctx.f{rb}.u32, 0xFFFFFFFFu));']
        # FM's bit i (from the left) is the word's 4-bit field i; ReXGlue reads FM from the other end.
        mask = sum(0xF << (4 * j) for j in range(8) if fields & (1 << (7 - j if common.REFERENCE_RULES else j)))
        if common.REFERENCE_RULES:
            return [f'ctx.fpscr.storeFromGuest((ctx.fpscr.loadFromHost() & 0x{~mask & 0xFFFFFFFF:08X}u) | '
                    f'(ctx.f{rb}.u32 & 0x{mask:08X}u));']
        return [f'ctx.fpscr.storeFromGuest({STATUS}::WriteFpscr(ctx.fpscr.loadFromHost(), ctx.f{rb}.u32, '
                f'0x{mask:08X}u));']
    if op == 59 and not rc:
        code = decode_rest(instr, rd, ra, rb, (w >> 6) & 31, (w >> 1) & 31, True)
        if code is not None:
            return code
    if op == 63 and not rc:
        code = decode_rest(instr, rd, ra, rb, (w >> 6) & 31, (w >> 1) & 0x3FF, False)
        if code is not None:
            return code
    if op == 48:
        instr.fpu = True
        return [f'ctx.f{rd}.f64 = double(std::bit_cast<float>(Load32(base, {ea(ra, s16(imm))})));']
    if op == 50:
        instr.fpu = True
        return [f'ctx.f{rd}.u64 = Load64(base, {ea(ra, s16(imm))});']
    if op == 52:
        instr.fpu = True
        return [f'Store32(base, {ea(ra, s16(imm))}, {stored_single(rd)});']
    if op == 54:
        instr.fpu = True
        return [f'Store64(base, {ea(ra, s16(imm))}, ctx.f{rd}.u64);']
    if op == 59 and not rc:
        xo, frc = (w >> 1) & 31, (w >> 6) & 31
        instr.fpu = True
        if xo in SINGLE and frc == 0:
            return [f'ctx.f{rd}.f64 = double(float(ctx.f{ra}.f64 {SINGLE[xo]} ctx.f{rb}.f64));']
        if xo == 25 and rb == 0:
            return [f'ctx.f{rd}.f64 = double(float(ctx.f{ra}.f64 * ctx.f{frc}.f64));']
        if xo in (28, 29, 30):
            return [f'ctx.f{rd}.f64 = double(float({fused(xo, ra, frc, rb)}));']
        raise Unsupported(f'opcode 59 xo {xo}')
    if op == 63 and not rc:
        xo, frc = (w >> 1) & 0x3FF, (w >> 6) & 31
        instr.fpu = True
        if xo in (0, 32) and not (w >> 21) & 3:
            return [f'ctx.cr{(w >> 23) & 7}.compare(ctx.f{ra}.f64, ctx.f{rb}.f64);']
        if xo == 12 and ra == 0:
            return [f'ctx.f{rd}.f64 = double(float(ctx.f{rb}.f64));']
        if xo == 72 and ra == 0:
            return [f'ctx.f{rd}.f64 = ctx.f{rb}.f64;']
        if xo == 40 and ra == 0:
            return [f'ctx.f{rd}.u64 = ctx.f{rb}.u64 ^ 0x8000000000000000ull;']
        if xo == 264 and ra == 0:
            return [f'ctx.f{rd}.u64 = ctx.f{rb}.u64 & ~0x8000000000000000ull;']
        xo5 = xo & 31
        if xo5 in DOUBLE and frc == 0:
            return [f'ctx.f{rd}.f64 = ctx.f{ra}.f64 {DOUBLE[xo5]} ctx.f{rb}.f64;']
        if xo5 == 25 and rb == 0:
            return [f'ctx.f{rd}.f64 = ctx.f{ra}.f64 * ctx.f{frc}.f64;']
        if xo5 in (28, 29):
            return [f'ctx.f{rd}.f64 = {fused(xo5, ra, frc, rb)};']
        raise Unsupported(f'opcode 63 xo {xo}')
    if op == 31:
        return decode_x(instr)
    return None


def decode_x(instr):
    w, _, rd, ra, rb, _, rc = instr.fields
    xo = (w >> 1) & 0x3FF
    if xo in X_FLOAT and not rc:
        instr.fpu = True
        return [X_FLOAT[xo].format(f=rd, ea=eax(ra, rb))]
    if xo in X_FLOAT_UPDATES and not rc:
        instr.fpu = True
        return update(ra, rd, f'ctx.r{ra}.u32 + ctx.r{rb}.u32', X_FLOAT_UPDATES[xo].format(f=rd, ea='ea', single=stored_single(rd)), False)
    if xo == 535:
        instr.fpu = True
        return [f'ctx.f{rd}.f64 = double(std::bit_cast<float>(Load32(base, {eax(ra, rb)})));']
    if xo == 663:
        instr.fpu = True
        return [f'Store32(base, {eax(ra, rb)}, {stored_single(rd)});']
    return None


def decode_rest(instr, rd, ra, rb, frc, xo, single):
    """The square roots, estimates, conversions, selects, the sign set and the negated fused operations; None for any
    other word."""
    xo5 = xo & 31
    unary = ra == 0 and frc == 0
    if single:
        if xo5 == 22 and unary:
            code = f'ctx.f{rd}.f64 = double(float(std::sqrt(ctx.f{rb}.f64)));'
        elif xo5 == 24 and unary:
            code = f'ctx.f{rd}.f64 = double(float(1.0 / ctx.f{rb}.f64));'
        elif xo5 == 31:
            code = f'ctx.f{rd}.f64 = double(float(-std::fma(ctx.f{ra}.f64, ctx.f{frc}.f64, ctx.f{rb}.f64)));'
        else:
            return None
    elif xo in FLOAT_CONVERT and ra == 0:
        code = FLOAT_CONVERT[xo].format(d=rd, b=rb)
        if common.REFERENCE_RULES:
            code = code.replace('>= double(LLONG_MAX)', '> double(LLONG_MAX)')
    elif xo == 136 and ra == 0:
        code = f'ctx.f{rd}.u64 = ctx.f{rb}.u64 | 0x8000000000000000ull;'
    elif xo5 == 22 and unary:
        code = f'ctx.f{rd}.f64 = std::sqrt(ctx.f{rb}.f64);'
    elif xo5 == 23:
        code = f'ctx.f{rd}.f64 = ctx.f{ra}.f64 >= 0.0 ? ctx.f{frc}.f64 : ctx.f{rb}.f64;'
    elif xo5 == 26 and unary:
        code = f'ctx.f{rd}.f64 = double(float(1.0 / std::sqrt(ctx.f{rb}.f64)));'
    elif xo5 == 31:
        code = f'ctx.f{rd}.f64 = -std::fma(ctx.f{ra}.f64, ctx.f{frc}.f64, ctx.f{rb}.f64);'
    elif xo5 == 30:
        code = f'ctx.f{rd}.f64 = -std::fma(ctx.f{ra}.f64, ctx.f{frc}.f64, -ctx.f{rb}.f64);'
    else:
        return None
    instr.fpu = True
    return [code]


def fused(xo, ra, frc, rb):
    """frA * frC + frB (xo 29), frA * frC - frB (28), -(frA * frC - frB) (30), the product and sum rounded once."""
    if xo == 29:
        return f'std::fma(ctx.f{ra}.f64, ctx.f{frc}.f64, ctx.f{rb}.f64)'
    difference = f'std::fma(ctx.f{ra}.f64, ctx.f{frc}.f64, -ctx.f{rb}.f64)'
    return difference if xo == 28 else f'-{difference}'
