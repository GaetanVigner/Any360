"""Load and store multiple and string, XER's moves with its byte count, the FPSCR bit, field and move forms, and the
VSCR moves. RN is the host's rounding mode; the other FPSCR bits and VSCR are kept beside the context
(any360/xdk/ppc_status.h) for these moves alone (layer/cpu/tests/isa_differences.json)."""
import struct

from ppc import common, system
from ppc.common import Unsupported, ea, eax, s16

STATUS = 'any360::xdk::ppc_status'
BYTE_COUNT = f'{STATUS}::t_xer_byte_count'

MISSED_READER = ("ppc: this code reads XER's byte count, which --whole-title found no reader of: an image of the title "
                 'was not given')


def reads_byte_count(word):
    """Whether the word is lswx, stswx or mfxer, the instructions that show XER's byte count (bit 31 not looked at, as
    decode() does not)."""
    return word & 0xFC0007FE in (0x7C00042A, 0x7C00052A) or word & 0xFC1FFFFE == 0x7C0102A6


def code_sections_at(image):
    """The executable sections of a loaded PE image as (offset in the image, bytes); the whole image when it has no
    header that says which."""
    if image[:2] == b'MZ':
        pe = struct.unpack_from('<I', image, 0x3C)[0]
        if image[pe:pe + 4] == b'PE\0\0':
            count, optional = struct.unpack_from('<H', image, pe + 6)[0], struct.unpack_from('<H', image, pe + 20)[0]
            headers = [struct.unpack_from('<8x2I20xI', image, pe + 24 + optional + 40 * k) for k in range(count)]
            sections = [(at, image[at:at + size]) for size, at, flags in headers if flags & 0x20000000]
            if sections:
                return sections
    return [(0, image)]


def code_sections(image):
    """code_sections_at(), the bytes alone."""
    return [data for _, data in code_sections_at(image)]


def title_reads_byte_count(images):
    """images: the bytes of every code module of a title. Every word of their executable sections is looked at, data
    among them too."""
    return any(reads_byte_count(word) for image in images for section in code_sections(image)
               for (word,) in struct.iter_unpack('>I', section[:len(section) & ~3]))


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    if op == 46:
        if ra >= rd:
            raise Unsupported('lmw with rA in the range loaded')
        return multiple(ea(ra, s16(imm))) + [f'ctx.r{r}.u64 = Load32(base, ea + {4 * (r - rd)}u);' for r in range(rd, 32)]
    if op == 47:
        return multiple(ea(ra, s16(imm))) + [f'Store32(base, ea + {4 * (r - rd)}u, ctx.r{r}.u32);' for r in range(rd, 32)]
    if op == 4 and w & 0x7FF == 1540 and not w & 0x001FF800:
        return [f'ctx.v{rd}.u64[0] = {STATUS}::t_vscr;', f'ctx.v{rd}.u64[1] = 0;']
    if op == 4 and w & 0x7FF == 1604 and not w & 0x03FF0000:
        return [f'{STATUS}::WriteVscr(ctx.v{rb}.u32[0]);']
    if op == 31:
        return decode_x(instr)
    if op == 63:
        return decode_fpscr(instr)
    return None


def multiple(address):
    return [f'ea = {address};', f'if (ea & 3) {STATUS}::NoteUnalignedMultiple(ea);']


def decode_x(instr):
    w, _, rd, ra, rb, _, rc = instr.fields
    xo = (w >> 1) & 0x3FF
    if xo in (339, 467) and ra | (rb << 5) == 1:
        code = system.decode(instr)
        if common.REFERENCE_RULES:
            return code
        if not common.KEEP_BYTE_COUNT:
            if xo == 339:
                raise SystemExit(MISSED_READER)
            return code
        if xo == 467:
            return code + [f'{BYTE_COUNT} = ctx.r{rd}.u32 & 0x7Fu;']
        return code + [f'ctx.r{rd}.u64 |= {BYTE_COUNT};']
    if rc:
        return None
    if xo in (597, 725):
        count = rb or 32
        registers = [(rd + k) % 32 for k in range((count + 3) // 4)]
        address = [f'ea = ctx.r{ra}.u32;' if ra else 'ea = 0u;']
        if xo == 725:
            return address + [store_word(r, 4 * k, min(count - 4 * k, 4)) for k, r in enumerate(registers)]
        if ra in registers:
            raise Unsupported('lswi with rA in the range loaded')
        return address + [load_word(r, 4 * k, min(count - 4 * k, 4)) for k, r in enumerate(registers)]
    if xo == 533:
        if not common.KEEP_BYTE_COUNT and not common.REFERENCE_RULES:
            raise SystemExit(MISSED_READER)
        if rd in (ra, rb):
            raise Unsupported('lswx with rD = rA or rB')
        lines = [f'ea = {eax(ra, rb)};', f'{{ const uint32_t count = {BYTE_COUNT};',
                 f'if (count == 0) {STATUS}::NoteEmptyStringLoad();']
        for k in range(32):
            r = (rd + k) % 32
            lines.append(f'if (count > {4 * k}u) {{ uint32_t word = 0; '
                         f'for (uint32_t i = 0; i < 4 && {4 * k}u + i < count; ++i) '
                         f'word |= uint32_t(Load8(base, ea + {4 * k}u + i)) << (24 - 8 * i); ctx.r{r}.u64 = word; }}')
        return lines + ['}']
    if xo == 661:
        if not common.KEEP_BYTE_COUNT and not common.REFERENCE_RULES:
            raise SystemExit(MISSED_READER)
        lines = [f'ea = {eax(ra, rb)};', f'{{ const uint32_t count = {BYTE_COUNT};']
        for k in range(32):
            r = (rd + k) % 32
            lines.append(f'if (count > {4 * k}u) for (uint32_t i = 0; i < 4 && {4 * k}u + i < count; ++i) '
                         f'Store8(base, ea + {4 * k}u + i, uint8_t(ctx.r{r}.u32 >> (24 - 8 * i)));')
        return lines + ['}']
    return None


def load_word(r, offset, size):
    """A register of a string load: its size bytes from the left of the low word, the rest of the register 0."""
    if size == 4:
        return f'ctx.r{r}.u64 = Load32(base, ea + {offset}u);'
    word = ' | '.join(f'uint32_t(Load8(base, ea + {offset + i}u)) << {24 - 8 * i}' for i in range(size))
    return f'ctx.r{r}.u64 = {word};'


def store_word(r, offset, size):
    if size == 4:
        return f'Store32(base, ea + {offset}u, ctx.r{r}.u32);'
    return ' '.join(f'Store8(base, ea + {offset + i}u, uint8_t(ctx.r{r}.u32 >> {24 - 8 * i}));' for i in range(size))


def decode_fpscr(instr):
    w, _, rd, _, _, _, rc = instr.fields
    xo = (w >> 1) & 0x3FF
    if xo in (38, 70) and not rc and not w & 0x001FF800:  # mtfsb1, mtfsb0: rd is crbD
        if rd in (1, 2):  # FEX and VX
            return []
        bit = f'0x{1 << (31 - rd):08X}u'
        if rd < 30:
            return [f'{STATUS}::SetFpscrBit(0u, {bit});' if xo == 38 else f'{STATUS}::WriteFpscr(0u, 0u, {bit});']
        change = f'SetFpscrBit(ctx.fpscr.loadFromHost(), {bit})' if xo == 38 else \
            f'WriteFpscr(ctx.fpscr.loadFromHost(), 0u, {bit})'
        return [f'ctx.fpscr.storeFromGuest({STATUS}::{change});']
    if xo == 134 and not rc and not w & 0x007F0800:  # mtfsfi
        field, imm = w >> 23 & 7, (w >> 12) & 0xF
        shift = 28 - 4 * field
        write = f'{STATUS}::WriteFpscr(0u, 0x{imm << shift:08X}u, 0x{0xF << shift:08X}u)'
        return [f'ctx.fpscr.storeFromGuest({write});' if field == 7 else f'{write};']
    if xo == 64 and not w & 0x0063F801:  # mcrfs
        to, source = (w >> 23) & 7, (w >> 18) & 7
        rn = 'ctx.fpscr.loadFromHost()' if source == 7 else '0u'
        return [f'{{ const uint32_t field = {STATUS}::MoveFpscrField({rn}, {source}u);'] + \
               [f'ctx.cr{to}.{name} = (field >> {3 - i}) & 1;' for i, name in enumerate(('lt', 'gt', 'eq', 'so'))] + ['}']
    return None
