"""The word's helpers and the statements every family of the PowerPC translator writes."""

IMAGE_BASE = 0x82000000
BCTR = 0x4E800420
CR_BITS = ('lt', 'gt', 'eq', 'so')

# The statements follow the console (docs/CPU.md, "The console's results"). True: ReXGlue's results instead, where the
# two differ, for the comparisons of whole functions with the titles' recompiled code (tools/cpu_e2e.py): what they
# prove is everything but those results, which cpu_isa_tests proves one instruction at a time.
REFERENCE_RULES = False
# Whether mtxer keeps XER's byte count for lswx, stswx and mfxer (--whole-title turns it off for a title with none).
KEEP_BYTE_COUNT = True


def is_bctr(w):
    """bcctr that branches always and sets no lr: bctr under any BI and ignored bits."""
    return w >> 26 == 19 and (w >> 1) & 0x3FF == 528 and not w & 1 and (w >> 21) & 0x14 == 0x14


class Unsupported(Exception):
    pass


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def s14(v):
    v &= 0xFFFC
    return v - 0x10000 if v & 0x8000 else v


def s26(v):
    v &= 0x3FFFFFC
    return v - 0x4000000 if v & 0x2000000 else v


def mask64(mb, me):
    """The PowerPC mask of bits mb..me (bit 0 the most significant of 64), wrapping when mb > me."""
    def ones_from(b):
        return (1 << (64 - b)) - 1
    if mb <= me:
        return ones_from(mb) & ~ones_from(me + 1) & 0xFFFFFFFFFFFFFFFF
    return (ones_from(mb) | (~ones_from(me + 1) & 0xFFFFFFFFFFFFFFFF)) & 0xFFFFFFFFFFFFFFFF


def ea(ra, d):
    return f'{d}u' if ra == 0 else f'ctx.r{ra}.u32 + {d}u' if d >= 0 else f'ctx.r{ra}.u32 - {-d}u'


def cr0(reg):
    return f'ctx.cr0.compare<int32_t>(ctx.r{reg}.s32, 0, ctx.xer);'


def eax(ra, rb):
    return f'ctx.r{rb}.u32' if ra == 0 else f'ctx.r{ra}.u32 + ctx.r{rb}.u32'


def load_statement(rd, load, cast, address):
    """rD from a load at address: zero-extended, or sign-extended through cast."""
    if cast:
        return f'ctx.r{rd}.s64 = {cast}({load}(base, {address}));'
    return f'ctx.r{rd}.u64 = {load}(base, {address});'


def update(ra, rd, address, access, load):
    """An update form: the access at ea, then ea into rA's low word."""
    if ra == 0 or (load and ra == rd):
        raise Unsupported('update form with rA 0 or rA = rD')
    return [f'ea = {address};', access, f'ctx.r{ra}.u32 = ea;']
