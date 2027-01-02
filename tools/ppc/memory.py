"""Loads, stores, reservations, cache instructions and storage barriers, and the accesses that may reach memory-mapped
I/O (mark_mmio). The floating-point and vector loads and stores are their own families'."""
import re

from ppc import common
from ppc.common import Unsupported, ea, eax, load_statement, s14, s16, update

LOADS = {34: 'Load8', 40: 'Load16'}
STORES = {38: ('Store8', 'u8'), 44: ('Store16', 'u16')}
X_LOADS = {23: 'Load32', 87: 'Load8', 279: 'Load16'}
X_STORES = {151: ('Store32', 'u32'), 215: ('Store8', 'u8'), 407: ('Store16', 'u16')}
UPDATE_LOADS = {33: ('Load32', None), 35: ('Load8', None), 41: ('Load16', None), 43: ('Load16', 'int16_t')}
UPDATE_STORES = {39: ('Store8', 'u8'), 45: ('Store16', 'u16')}
X_UPDATE_LOADS = {55: ('Load32', None), 119: ('Load8', None), 311: ('Load16', None), 53: ('Load64', None),
                  375: ('Load16', 'int16_t'), 373: ('Load32', 'int32_t')}
X_UPDATE_STORES = {183: ('Store32', 'u32'), 247: ('Store8', 'u8'), 439: ('Store16', 'u16'), 181: ('Store64', 'u64')}
X_REST_LOADS = {21: ('Load64', None), 343: ('Load16', 'int16_t'), 341: ('Load32', 'int32_t')}

EIEIO = 0x7C0006AC
# The loads and stores whose access goes through ANY360_CPU_MM_LOADn / ANY360_CPU_MM_STOREn when their base may be
# a memory-mapped I/O address: (opcode, None) for the D and DS forms (DS: the low two bits 0), (31, xo) for the X forms.
MMIO_D_FORMS = {34, 40, 32, 38, 44, 36, 52, 54}
MMIO_DS_FORMS = {58, 62}
MMIO_X_FORMS = {87, 279, 23, 21, 790, 534, 215, 407, 151, 149, 918, 662, 247, 439, 183, 181, 663, 727, 983, 695}
MMIO_UPPER = set(range(0x7FC8, 0x7FD0)) | {0x7FEA}
MMIO_ACCESS = re.compile(r'\b(Load|Store)(8|16|32|64)\(base, ')


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    if op in UPDATE_LOADS:
        load, cast = UPDATE_LOADS[op]
        return update(ra, rd, ea(ra, s16(imm)), load_statement(rd, load, cast, 'ea'), True)
    if op in UPDATE_STORES:
        name, field = UPDATE_STORES[op]
        return update(ra, rd, ea(ra, s16(imm)), f'{name}(base, ea, ctx.r{rd}.{field});', False)
    if op == 42:
        return [load_statement(rd, 'Load16', 'int16_t', ea(ra, s16(imm)))]
    if op == 58 and w & 3 == 1:
        return update(ra, rd, ea(ra, s14(imm)), load_statement(rd, 'Load64', None, 'ea'), True)
    if op == 58 and w & 3 == 2:
        return [load_statement(rd, 'Load32', 'int32_t', ea(ra, s14(imm)))]
    if op == 62 and w & 3 == 1:
        return update(ra, rd, ea(ra, s14(imm)), f'Store64(base, ea, ctx.r{rd}.u64);', False)
    if op == 32:
        return [f'ctx.r{rd}.u64 = Load32(base, {ea(ra, s16(imm))});']
    if op == 36:
        return [f'Store32(base, {ea(ra, s16(imm))}, ctx.r{rd}.u32);']
    if op == 37:
        if ra == 0:
            raise Unsupported('stwu with rA 0')
        return [f'ea = {ea(ra, s16(imm))};', f'Store32(base, ea, ctx.r{rd}.u32);', f'ctx.r{ra}.u32 = ea;']
    if op == 58 and w & 3 == 0:
        return [f'ctx.r{rd}.u64 = Load64(base, {ea(ra, s14(imm))});']
    if op == 62 and w & 3 == 0:
        return [f'Store64(base, {ea(ra, s14(imm))}, ctx.r{rd}.u64);']
    if op in LOADS:
        return [f'ctx.r{rd}.u64 = {LOADS[op]}(base, {ea(ra, s16(imm))});']
    if op in STORES:
        name, field = STORES[op]
        return [f'{name}(base, {ea(ra, s16(imm))}, ctx.r{rd}.{field});']
    if op == 31:
        return decode_x(instr)
    return None


def decode_x(instr):
    w, _, rd, ra, rb, _, rc = instr.fields
    xo = (w >> 1) & 0x3FF
    if (xo == 246 or (xo == 54 and rd == 0)) and not rc:
        return []
    if xo in (342, 374, 822) and not rc:  # dst(t), dstst(t), dss, dssall: prefetch hints
        return []
    if xo in X_UPDATE_LOADS and not rc:
        load, cast = X_UPDATE_LOADS[xo]
        return update(ra, rd, f'ctx.r{ra}.u32 + ctx.r{rb}.u32', load_statement(rd, load, cast, 'ea'), True)
    if xo in X_UPDATE_STORES and not rc:
        name, field = X_UPDATE_STORES[xo]
        return update(ra, rd, f'ctx.r{ra}.u32 + ctx.r{rb}.u32', f'{name}(base, ea, ctx.r{rd}.{field});', False)
    if xo in X_REST_LOADS and not rc:
        load, cast = X_REST_LOADS[xo]
        return [load_statement(rd, load, cast, eax(ra, rb))]
    if xo == 149 and not rc:
        return [f'Store64(base, {eax(ra, rb)}, ctx.r{rd}.u64);']
    if xo in (534, 790) and not rc:
        load = 'Load32' if xo == 534 else 'Load16'
        return [f'ctx.r{rd}.u64 = std::byteswap({load}(base, {eax(ra, rb)}));']
    if xo in (662, 918) and not rc:
        name, field = ('Store32', 'u32') if xo == 662 else ('Store16', 'u16')
        return [f'{name}(base, {eax(ra, rb)}, std::byteswap(ctx.r{rd}.{field}));']
    if xo in (20, 84):
        width = 32 if xo == 20 else 64
        if not common.REFERENCE_RULES:
            return [f'ea = {eax(ra, rb)};', f'ctx.reserved.u{width} = guest_reservation::Reserve<uint{width}_t>(Raw(base, ea), ea);',
                    f'ctx.r{rd}.u64 = std::byteswap(ctx.reserved.u{width});']
        return [f'ea = {eax(ra, rb)};', f'ctx.reserved.u{width} = *reinterpret_cast<uint{width}_t*>(Raw(base, ea));',
                f'ctx.r{rd}.u64 = std::byteswap(ctx.reserved.u{width});']
    if xo in (150, 214) and rc:
        width = 32 if xo == 150 else 64
        store = (f'__sync_bool_compare_and_swap(reinterpret_cast<uint{width}_t*>(Raw(base, ea)), '
                 if common.REFERENCE_RULES else f'guest_reservation::StoreConditional<uint{width}_t>(Raw(base, ea), ea, ')
        return [f'ea = {eax(ra, rb)};', 'ctx.cr0.lt = 0;', 'ctx.cr0.gt = 0;',
                f'ctx.cr0.eq = {store}ctx.reserved.u{width}, std::byteswap(ctx.r{rd}.u{width}));', 'ctx.cr0.so = ctx.xer.so;']
    if xo == 1014 and rd in (0, 1) and not rc:
        size = 32 if rd == 0 else 128
        return [f'ea = ({eax(ra, rb)}) & ~{size - 1}u;', f'std::memset(Raw(base, ea), 0, {size});']
    if xo in X_LOADS:
        return [f'ctx.r{rd}.u64 = {X_LOADS[xo]}(base, {eax(ra, rb)});']
    if xo in X_STORES:
        name, field = X_STORES[xo]
        return [f'{name}(base, {eax(ra, rb)}, ctx.r{rd}.{field});']
    if xo == 598 and not rc and (w >> 21) & 3 == 0:  # sync (L = 0): orders a store before a later load too
        # A locked no-op on the stack: a full fence for ordinary memory. It relies on every non-temporal store to guest
        # memory ending with sfence before it returns (ZeroPages, layer/sys/src/memory.cpp).
        return ['__asm__ volatile("lock orl $0, (%%rsp)" : : : "memory", "cc");']
    if xo in (598, 854) and not rc:  # lwsync, eieio: the host keeps their order, the compiler must too
        return ['__asm__ volatile("" ::: "memory");']
    if (xo in (86, 278) or (xo == 982 and rd == 0)) and not rc:
        return []
    return None


def mark_mmio(instructions):
    """Marks the loads and stores whose base register may hold a memory-mapped I/O address, in the function's order:
    lis of an I/O page sets the register (lis of anything else clears it), oris of one sets it, or (mr) and ori copy
    the source's mark; a marked base (rA, or rA or rB in the X forms) or an eieio right after the access makes it an
    I/O access, whose statements then load and store through ANY360_CPU_MM_LOADn / ANY360_CPU_MM_STOREn."""
    marked = 0
    for k, i in enumerate(instructions):
        w = i.word
        op, rd, ra, rb = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        xo = (w >> 1) & 0x3FF
        if op in MMIO_D_FORMS or (op in MMIO_DS_FORMS and not w & 3):
            bases = 1 << ra
        elif op == 31 and xo in MMIO_X_FORMS:
            bases = (1 << ra) | (1 << rb)
        else:
            bases = 0
        if bases:
            following = instructions[k + 1].word if k + 1 < len(instructions) else None
            if following == EIEIO or marked & bases:
                i.code = [MMIO_ACCESS.sub(lambda m: f'ANY360_CPU_MM_{m.group(1).upper()}{m.group(2)}(base, ', c)
                          for c in i.code]
                i.mmio = True
        if op == 15 and ra == 0:
            marked = marked | (1 << rd) if (w & 0xFFFF) in MMIO_UPPER else marked & ~(1 << rd)
        elif op == 25 and (w & 0xFFFF) in MMIO_UPPER:
            marked |= 1 << ra
        elif op == 31 and xo == 444:
            marked = marked | (1 << ra) if marked & ((1 << rd) | (1 << rb)) else marked & ~(1 << ra)
        elif op == 24:
            marked = marked | (1 << ra) if marked & (1 << rd) else marked & ~(1 << ra)
