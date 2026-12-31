"""Integer instructions: arithmetic, carries, logic, rotates, shifts, extensions, multiplies and divides."""
from ppc import common
from ppc.common import cr0, mask64, s16

X_LOGICAL = {28: '{s} & {b}', 60: '{s} & ~{b}', 316: '{s} ^ {b}', 124: '~({s} | {b})'}
EXTEND = {922: 's16', 954: 's8', 986: 's32'}
X_REST_LOGICAL = {412: '{s} | ~{b}', 284: '~({s} ^ {b})', 476: '~({s} & {b})'}
WIDE_ARITHMETIC = {
    75: 'ctx.r{d}.s64 = (int64_t(ctx.r{a}.s32) * int64_t(ctx.r{b}.s32)) >> 32;',
    11: 'ctx.r{d}.u64 = (uint64_t(ctx.r{a}.u32) * uint64_t(ctx.r{b}.u32)) >> 32;',
    73: 'ctx.r{d}.s64 = static_cast<int64_t>((static_cast<__int128>(ctx.r{a}.s64) * static_cast<__int128>(ctx.r{b}.s64)) >> 64);',
    9: 'ctx.r{d}.u64 = static_cast<uint64_t>((static_cast<unsigned __int128>(ctx.r{a}.u64) * '
       'static_cast<unsigned __int128>(ctx.r{b}.u64)) >> 64);',
    233: 'ctx.r{d}.s64 = static_cast<int64_t>(ctx.r{a}.u64 * ctx.r{b}.u64);',
    491: 'ctx.r{d}.u64 = uint32_t((ctx.r{b}.s32 && !(ctx.r{a}.s32 == INT32_MIN && ctx.r{b}.s32 == -1)) ? '
         'ctx.r{a}.s32 / ctx.r{b}.s32 : 0);',
    459: 'ctx.r{d}.u64 = uint32_t(ctx.r{b}.u32 ? ctx.r{a}.u32 / ctx.r{b}.u32 : 0);',
    489: 'ctx.r{d}.s64 = (ctx.r{b}.s64 && !(ctx.r{a}.s64 == INT64_MIN && ctx.r{b}.s64 == -1)) ? '
         'ctx.r{a}.s64 / ctx.r{b}.s64 : 0;',
    457: 'ctx.r{d}.u64 = ctx.r{b}.u64 ? ctx.r{a}.u64 / ctx.r{b}.u64 : 0;'}


def extended(d, x, y, wide):
    """rD = wide + CA, wide the 64-bit sum whose low word is x + y; CA the carry out of x + y + CA."""
    return [f'{{ const uint32_t x = {x}, sum = x + {y};',
            'const uint8_t carry = (sum < x) | (uint32_t(sum + ctx.xer.ca) < ctx.xer.ca);',
            f'ctx.r{d}.u64 = {wide} + ctx.xer.ca;', 'ctx.xer.ca = carry; }']


CARRY = {
    10: lambda d, a, b: [f'ctx.xer.ca = ctx.r{a}.u32 + ctx.r{b}.u32 < ctx.r{a}.u32;',
                         f'ctx.r{d}.u64 = ctx.r{a}.u64 + ctx.r{b}.u64;'],
    8: lambda d, a, b: [f'ctx.xer.ca = ctx.r{b}.u32 >= ctx.r{a}.u32;', f'ctx.r{d}.u64 = ctx.r{b}.u64 - ctx.r{a}.u64;'],
    138: lambda d, a, b: extended(d, f'ctx.r{a}.u32', f'ctx.r{b}.u32', f'ctx.r{a}.u64 + ctx.r{b}.u64'),
    136: lambda d, a, b: extended(d, f'~ctx.r{a}.u32', f'ctx.r{b}.u32', f'~ctx.r{a}.u64 + ctx.r{b}.u64'),
    234: lambda d, a, b: extended(d, f'ctx.r{a}.u32', '0xFFFFFFFFu', f'ctx.r{a}.u64 + 0xFFFFFFFFFFFFFFFFull'),
    232: lambda d, a, b: extended(d, f'~ctx.r{a}.u32', '0xFFFFFFFFu', f'~ctx.r{a}.u64 + 0xFFFFFFFFFFFFFFFFull'),
    200: lambda d, a, b: [f'{{ const uint32_t x = ~ctx.r{a}.u32;', 'const uint8_t carry = uint32_t(x + ctx.xer.ca) < x;',
                          f'ctx.r{d}.u64 = ~ctx.r{a}.u64 + ctx.xer.ca;', 'ctx.xer.ca = carry; }'],
}

# OV of the OE forms, by the extended opcode without OE. The sums and differences: a carry into the sign of the low
# word that does not come out of it, x + y being the operands added (32-bit mode: PEM 4.1.2). The products and quotients:
# the exact result does not fit.
OVERFLOW = {
    **{xo: ('uint32_t(oa)', 'uint32_t(ob)') for xo in (266, 10, 138)},
    **{xo: ('~uint32_t(oa)', 'uint32_t(ob)') for xo in (40, 8, 136)},
    234: ('uint32_t(oa)', '0xFFFFFFFFu'), 232: ('~uint32_t(oa)', '0xFFFFFFFFu'), 202: ('uint32_t(oa)', '0u'),
    200: ('~uint32_t(oa)', '0u'), 104: ('~uint32_t(oa)', '0u'),
    235: 'int64_t(int32_t(oa)) * int32_t(ob) != int32_t(int64_t(int32_t(oa)) * int32_t(ob))',
    233: '[](int64_t x, int64_t y) { int64_t p; return __builtin_mul_overflow(x, y, &p); }(int64_t(oa), int64_t(ob))',
    491: 'uint32_t(ob) == 0 || (uint32_t(oa) == 0x80000000u && uint32_t(ob) == 0xFFFFFFFFu)', 459: 'uint32_t(ob) == 0',
    489: 'ob == 0 || (oa == 0x8000000000000000ull && ob == 0xFFFFFFFFFFFFFFFFull)', 457: 'ob == 0'}


def overflowing(fields):
    """An OE form: the plain form's statements, then OV and SO (PEM, XER), then the record form's cr0, which copies the
    new SO."""
    w, op, rd, ra, rb, imm, rc = fields
    xo = (w >> 1) & 0x1FF
    plain = decode_x((w & ~0x401, op, rd, ra, rb, imm & ~0x401, 0))
    if plain is None:
        return None
    rule = OVERFLOW[xo]
    if isinstance(rule, tuple):
        rule = f'((({rule[0]}) ^ ctx.r{rd}.u32) & (({rule[1]}) ^ ctx.r{rd}.u32)) >> 31'
    return ([f'{{ [[maybe_unused]] const uint64_t oa = ctx.r{ra}.u64, ob = ctx.r{rb}.u64;'] + plain +
            [f'ctx.xer.ov = {rule};', 'ctx.xer.so |= ctx.xer.ov; }'] + ([cr0(rd)] if rc else []))


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    if op == 29:
        return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 & {imm << 16};', cr0(ra)]
    if op == 27:
        return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 ^ {imm << 16};']
    if op == 23:
        m = mask64(((w >> 6) & 31) + 32, ((w >> 1) & 31) + 32)
        if m == 0xFFFFFFFF:
            return [f'ctx.r{ra}.u64 = std::rotl(ctx.r{rd}.u32, ctx.r{rb}.u8 & 0x1F);'] + ([cr0(ra)] if rc else [])
        return [f'ctx.r{ra}.u64 = std::rotl(uint64_t(ctx.r{rd}.u32) | (uint64_t(ctx.r{rd}.u32) << 32), '
                f'ctx.r{rb}.u8 & 0x1F) & 0x{m:X}ull;'] + ([cr0(ra)] if rc else [])
    if op == 30 and (w >> 2) & 7 == 2:
        sh = rb | (((w >> 1) & 1) << 5)
        field = (w >> 5) & 0x3F
        m = mask64(((field & 1) << 5) | (field >> 1), 63 - sh)
        rot = f'std::rotl(ctx.r{rd}.u64, {sh})' if sh else f'ctx.r{rd}.u64'
        return [f'ctx.r{ra}.u64 = {rot} & 0x{m:X}ull;'] + ([cr0(ra)] if rc else [])
    if op == 30 and (w >> 1) & 15 in (8, 9):  # rldcl, rldcr: rotated by rB's low six bits
        field = (w >> 5) & 0x3F
        m6 = ((field & 1) << 5) | (field >> 1)
        m = mask64(m6, 63) if (w >> 1) & 15 == 8 else mask64(0, m6)
        return [f'ctx.r{ra}.u64 = std::rotl(ctx.r{rd}.u64, ctx.r{rb}.u8 & 0x3F) & 0x{m:X}ull;'] + ([cr0(ra)] if rc else [])
    if op == 14:
        return [f'ctx.r{rd}.s64 = {s16(imm)};' if ra == 0 else f'ctx.r{rd}.s64 = ctx.r{ra}.s64 + {s16(imm)};']
    if op == 15:
        shifted = s16(imm) << 16
        return [f'ctx.r{rd}.s64 = {shifted}ll;' if ra == 0 else f'ctx.r{rd}.s64 = ctx.r{ra}.s64 + {shifted}ll;']
    if op == 24:
        if rd == ra == 0 and imm == 0:
            return []
        return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 | {imm};']
    if op == 25:
        return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 | {imm << 16};']
    if op == 26:
        return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 ^ {imm};']
    if op == 28:
        return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 & {imm};', cr0(ra)]
    if op == 7:
        return [f'ctx.r{rd}.s64 = static_cast<int64_t>(ctx.r{ra}.u64 * static_cast<uint64_t>({s16(imm)}ll));']
    if op == 8:
        k = s16(imm)
        return [f'ctx.xer.ca = ctx.r{ra}.u32 <= {k & 0xFFFFFFFF}u;',
                f'ctx.r{rd}.u64 = static_cast<uint64_t>({k}ll) - ctx.r{ra}.u64;']
    if op in (12, 13):
        k = s16(imm)
        return [f'ctx.xer.ca = ctx.r{ra}.u32 > {~k & 0xFFFFFFFF}u;',
                f'ctx.r{rd}.s64 = ctx.r{ra}.s64 + {k};'] + ([cr0(rd)] if op == 13 else [])
    if op == 20:
        sh, mb, me = rb, (w >> 6) & 31, (w >> 1) & 31
        m = mask64(mb + 32, me + 32)
        return [f'ctx.r{ra}.u64 = (std::rotl(uint64_t(ctx.r{rd}.u32) | (uint64_t(ctx.r{rd}.u32) << 32), {sh}) & '
                f'0x{m:X}ull) | (ctx.r{ra}.u64 & 0x{~m & 0xFFFFFFFFFFFFFFFF:X}ull);'] + ([cr0(ra)] if rc else [])
    if op == 30 and (w >> 2) & 7 in (0, 1, 3):
        xo = (w >> 2) & 7
        sh = rb | (((w >> 1) & 1) << 5)
        field = (w >> 5) & 0x3F
        m6 = ((field & 1) << 5) | (field >> 1)
        m = mask64(m6, 63) if xo == 0 else mask64(0, m6) if xo == 1 else mask64(m6, 63 - sh)
        rot = f'std::rotl(ctx.r{rd}.u64, {sh})' if sh else f'ctx.r{rd}.u64'
        if xo == 3:
            code = f'ctx.r{ra}.u64 = ({rot} & 0x{m:X}ull) | (ctx.r{ra}.u64 & 0x{~m & 0xFFFFFFFFFFFFFFFF:X}ull);'
        else:
            code = f'ctx.r{ra}.u64 = {rot} & 0x{m:X}ull;'
        return [code] + ([cr0(ra)] if rc else [])
    if op == 21:
        sh, mb, me = rb, (w >> 6) & 31, (w >> 1) & 31
        m = mask64(mb + 32, me + 32)
        if m == 0xFFFFFFFF:
            word = f'std::rotl(ctx.r{rd}.u32, {sh})' if sh else f'ctx.r{rd}.u32'
            return [f'ctx.r{ra}.u64 = {word};'] + ([cr0(ra)] if rc else [])
        rot = (f'std::rotl(uint64_t(ctx.r{rd}.u32) | (uint64_t(ctx.r{rd}.u32) << 32), {sh})' if sh
               else f'(uint64_t(ctx.r{rd}.u32) | (uint64_t(ctx.r{rd}.u32) << 32))')
        return [f'ctx.r{ra}.u64 = {rot} & 0x{m:X}ull;'] + ([cr0(ra)] if rc else [])
    if op == 31:
        return decode_x(instr.fields)
    return None


def decode_x(fields):
    w, _, rd, ra, rb, _, rc = fields
    xo = (w >> 1) & 0x3FF
    if xo & 0x200 and xo & 0x1FF in OVERFLOW:
        return overflowing(fields)
    record = [cr0(ra)] if rc else []
    arithmetic = [cr0(rd)] if rc else []
    if xo == 444 and rd == ra == rb and not rc:
        return []
    if xo in X_REST_LOGICAL:
        value = X_REST_LOGICAL[xo].format(s=f'ctx.r{rd}.u64', b=f'ctx.r{rb}.u64')
        return [f'ctx.r{ra}.u64 = {value};'] + record
    if xo in (27, 539):
        shift = '<<' if xo == 27 else '>>'
        return [f'ctx.r{ra}.u64 = ctx.r{rb}.u8 & 0x40 ? 0 : (ctx.r{rd}.u64 {shift} (ctx.r{rb}.u8 & 0x3F));'] + record
    if xo == 792 and not common.REFERENCE_RULES:
        return [f'{{ const int64_t s = ctx.r{rd}.s32; const uint32_t n = ctx.r{rb}.u32 & 0x3F;',
                'ctx.xer.ca = (s < 0) & ((s & ((1ll << n) - 1)) != 0);', f'ctx.r{ra}.s64 = s >> n; }}'] + record
    if xo == 794 and not common.REFERENCE_RULES:
        return [f'{{ const int64_t s = ctx.r{rd}.s64; const uint32_t n = ctx.r{rb}.u32 & 0x3F; '
                f'const bool all = ctx.r{rb}.u32 & 0x40;',
                'ctx.xer.ca = (s < 0) & (all | ((s & ((1ull << n) - 1)) != 0));',
                f'ctx.r{ra}.s64 = s >> (all ? 63 : n); }}'] + record
    if xo == 792:
        return [f'{{ const uint32_t amount = ctx.r{rb}.u32 & 0x3F, n = amount > 31 ? 31 : amount;',
                f'ctx.xer.ca = (ctx.r{rd}.s32 < 0) & ((ctx.r{rd}.u32 & ((1u << n) - 1)) != 0);',
                f'ctx.r{ra}.s64 = ctx.r{rd}.s32 >> n; }}'] + record
    if xo == 794:
        return [f'{{ const uint64_t amount = ctx.r{rb}.u64 & 0x7F, n = amount > 63 ? 63 : amount;',
                f'ctx.xer.ca = (ctx.r{rd}.s64 < 0) & ((ctx.r{rd}.u64 & ((1ull << n) - 1)) != 0);',
                f'ctx.r{ra}.s64 = ctx.r{rd}.s64 >> n; }}'] + record
    if xo >> 1 == 413:
        sh = rb | ((xo & 1) << 5)
        if sh == 0:
            return ['ctx.xer.ca = 0;', f'ctx.r{ra}.s64 = ctx.r{rd}.s64;'] + record
        return [f'ctx.xer.ca = (ctx.r{rd}.s64 < 0) & ((ctx.r{rd}.u64 & 0x{(1 << sh) - 1:X}ull) != 0);',
                f'ctx.r{ra}.s64 = ctx.r{rd}.s64 >> {sh};'] + record
    if xo == 58 and rb == 0:
        return [f'ctx.r{ra}.u64 = std::countl_zero(ctx.r{rd}.u64);'] + record
    if xo in CARRY and (rb == 0) >= (xo in (200, 232, 234)):
        return CARRY[xo](rd, ra, rb) + arithmetic
    if xo in WIDE_ARITHMETIC:
        return [WIDE_ARITHMETIC[xo].format(d=rd, a=ra, b=rb)] + arithmetic
    if xo in X_LOGICAL:
        value = X_LOGICAL[xo].format(s=f'ctx.r{rd}.u64', b=f'ctx.r{rb}.u64')
        return [f'ctx.r{ra}.u64 = {value};'] + record
    if xo in EXTEND and rb == 0:
        return [f'ctx.r{ra}.s64 = ctx.r{rd}.{EXTEND[xo]};'] + record
    if xo == 26 and rb == 0:
        return [f'ctx.r{ra}.u64 = std::countl_zero(ctx.r{rd}.u32);'] + record
    if xo in (24, 536):
        shift = '<<' if xo == 24 else '>>'
        return [f'ctx.r{ra}.u64 = ctx.r{rb}.u8 & 0x20 ? 0 : (ctx.r{rd}.u32 {shift} (ctx.r{rb}.u8 & 0x1F));'] + record
    if xo == 824:
        if rb == 0:
            return ['ctx.xer.ca = 0;', f'ctx.r{ra}.s64 = ctx.r{rd}.s32;'] + record
        return [f'ctx.xer.ca = (ctx.r{rd}.s32 < 0) & ((ctx.r{rd}.u32 & 0x{(1 << rb) - 1:X}u) != 0);',
                f'ctx.r{ra}.s64 = ctx.r{rd}.s32 >> {rb};'] + record
    if xo == 202 and rb == 0:
        return [f'{{ const uint32_t addend = ctx.r{ra}.u32;', f'ctx.r{rd}.u64 = ctx.r{ra}.u64 + ctx.xer.ca;',
                f'ctx.xer.ca = ctx.r{rd}.u32 < addend; }}'] + arithmetic
    if xo == 40:
        return [f'ctx.r{rd}.u64 = ctx.r{rb}.u64 - ctx.r{ra}.u64;'] + arithmetic
    if xo == 235:
        return [f'ctx.r{rd}.s64 = int64_t(ctx.r{ra}.s32) * int64_t(ctx.r{rb}.s32);'] + arithmetic
    if xo == 104 and rb == 0:
        return [f'ctx.r{rd}.s64 = static_cast<int64_t>(-ctx.r{ra}.u64);'] + arithmetic
    if xo == 444:
        value = f'ctx.r{rd}.u64' if rd == rb else f'ctx.r{rd}.u64 | ctx.r{rb}.u64'
        return [f'ctx.r{ra}.u64 = {value};'] + ([cr0(ra)] if rc else [])
    if xo == 266 and not (w >> 10) & 1:
        return [f'ctx.r{rd}.u64 = ctx.r{ra}.u64 + ctx.r{rb}.u64;'] + ([cr0(rd)] if rc else [])
    return None
