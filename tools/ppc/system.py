"""Moves to and from the special registers, the machine state, the time base and the condition register."""
from ppc import common
from ppc.common import CR_BITS, Unsupported


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    if op == 19 and (w >> 1) & 0x3FF == 0 and not w & 0x0063F801:
        return [f'ctx.cr{(w >> 23) & 7} = ctx.cr{(w >> 18) & 7};']
    if w == 0x4C00012C:  # isync
        return ['__asm__ volatile("" ::: "memory");']
    if op == 31:
        return decode_x(instr)
    return None


def decode_x(instr):
    w, _, rd, ra, rb, _, rc = instr.fields
    xo = (w >> 1) & 0x3FF
    if xo == 19 and not rc and not w & 0x001FF800:
        bits = ' | '.join(f'(uint64_t(ctx.cr{i // 4}.{CR_BITS[i % 4]}) << {31 - i})' for i in range(32))
        return [f'ctx.r{rd}.u64 = {bits};']
    if xo == 19 and not rc and (w >> 20) & 1:
        fxm = (w >> 12) & 0xFF
        field = next((i for i in range(8) if fxm & (0x80 >> i)), 0)
        shift = 28 - 4 * field
        bits = ' | '.join(f'(uint64_t(ctx.cr{field}.{CR_BITS[b]}) << {shift + 3 - b})' for b in range(4))
        return [f'ctx.r{rd}.u64 = {bits};']
    if xo == 144 and not rc:
        fxm = (w >> 12) & 0xFF
        return [f'ctx.cr{f}.{CR_BITS[b]} = (ctx.r{rd}.u32 & 0x{1 << (28 - 4 * f + 3 - b):X}u) != 0;'
                for f in range(8) if fxm & (0x80 >> f) for b in range(4)]
    if xo == 467 and ((w >> 16) & 31) | (((w >> 11) & 31) << 5) == 1:
        return [f'ctx.xer.{name} = (ctx.r{rd}.u64 & 0x{bit:X}) != 0;'
                for name, bit in (('so', 0x80000000), ('ov', 0x40000000), ('ca', 0x20000000))]
    if xo == 339 and ((w >> 16) & 31) | (((w >> 11) & 31) << 5) == 1:
        return [f'ctx.r{rd}.u64 = (uint64_t(ctx.xer.so) << 31) | (uint64_t(ctx.xer.ov) << 30) | (uint64_t(ctx.xer.ca) << 29);']
    if xo == 512 and not rc and not w & 0x007FF800:  # mcrxr
        f = (w >> 23) & 7
        return [f'ctx.cr{f}.lt = ctx.xer.so;', f'ctx.cr{f}.gt = ctx.xer.ov;', f'ctx.cr{f}.eq = ctx.xer.ca;',
                f'ctx.cr{f}.so = 0;', 'ctx.xer.so = ctx.xer.ov = ctx.xer.ca = 0;']
    if xo == 83 and not ra and not rb:
        read = 'ANY360_CPU_CHECK_GLOBAL_LOCK()' if common.REFERENCE_RULES else 'ctx.msr & 0x8000'
        return ['std::atomic_thread_fence(std::memory_order_seq_cst);', f'ctx.r{rd}.u64 = {read};']
    if xo == 178 and ra == 1 and not rb:
        # r13 holds the PCR's address, whose bit 0x8000 is clear on the console and may be set here.
        bits = 0x8020 if rd != 13 or common.REFERENCE_RULES else 0x20
        return ['std::atomic_thread_fence(std::memory_order_seq_cst);',
                f'ctx.msr = (ctx.r{rd}.u32 & 0x{bits:X}) | (ctx.msr & ~0x8020);',
                'ANY360_CPU_ENTER_GLOBAL_LOCK();' if rd == 13 else 'ANY360_CPU_LEAVE_GLOBAL_LOCK();']
    if xo == 371:
        tbr = ra | (rb << 5)
        if tbr not in (268, 269):
            raise Unsupported(f'mftb {tbr}')
        return [f'ctx.r{rd}.u64 = ANY360_CPU_QUERY_TIMEBASE(){" >> 32" if tbr == 269 else ""};']
    if xo in (339, 467):
        spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5)
        if spr == 256:  # VRSAVE
            return [f'ctx.r{rd}.u64 = any360::xdk::ppc_status::ReadVrsave();' if xo == 339 else
                    f'any360::xdk::ppc_status::t_vrsave = ctx.r{rd}.u32;']
        name = {8: 'lr', 9: 'ctr'}.get(spr)
        if not name:
            raise Unsupported(f'spr {spr}')
        register = 'ctx.lr' if name == 'lr' else 'ctx.ctr.u64'
        return [f'ctx.r{rd}.u64 = {register};' if xo == 339 else f'{register} = ctx.r{rd}.u64;']
    return None
