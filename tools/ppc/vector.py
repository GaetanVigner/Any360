"""VMX and VMX128 instructions."""
import struct

from ppc import common
from ppc.common import Unsupported

VECTOR_X = {103: 'lvx', 231: 'stvx', 519: 'lvlx', 551: 'lvrx', 199: 'stvewx', 647: 'stvlx', 6: 'lvsl', 38: 'lvsr',
            679: 'stvrx', 167: 'stvehx', 7: 'lvebx', 39: 'lvehx', 71: 'lvewx', 359: 'lvxl', 775: 'lvlxl', 807: 'lvrxl',
            135: 'stvebx', 487: 'stvxl', 903: 'stvlxl', 935: 'stvrxl'}
VMX_VX = {10: 'vaddfp', 74: 'vsubfp', 1156: 'vor', 1220: 'vxor', 1028: 'vand', 1092: 'vandc', 1284: 'vnor',
          140: 'vmrghw', 396: 'vmrglw', 652: 'vspltw', 908: 'vspltisw', 842: 'vcfsx', 780: 'vspltisb', 844: 'vspltish',
          266: 'vrefp', 330: 'vrsqrtefp', 1034: 'vmaxfp', 1098: 'vminfp', 388: 'vslw', 644: 'vsrw', 900: 'vsraw',
          778: 'vcfux', 970: 'vctsxs', 198: 'vcmpeqfp', 1222: 'vcmpeqfp.', 454: 'vcmpgefp', 1478: 'vcmpgefp.',
          710: 'vcmpgtfp', 1734: 'vcmpgtfp.', 966: 'vcmpbfp', 1990: 'vcmpbfp.', 134: 'vcmpequw', 1158: 'vcmpequw.',
          906: 'vctuxs', 260: 'vslb', 0: 'vaddubm', 64: 'vadduhm', 128: 'vadduwm', 512: 'vaddubs', 640: 'vadduws',
          1088: 'vsubuhm', 386: 'vmaxsw', 1282: 'vavgsb', 1346: 'vavgsh', 582: 'vcmpgtuh', 12: 'vmrghb', 76: 'vmrghh',
          268: 'vmrglb', 332: 'vmrglh', 524: 'vspltb', 588: 'vsplth', 526: 'vupkhsb', 590: 'vupkhsh', 654: 'vupklsb',
          718: 'vupklsh', 708: 'vsr', 522: 'vrfin', 586: 'vrfiz', 650: 'vrfip', 714: 'vrfim', 394: 'vexptefp',
          458: 'vlogefp', 462: 'vpkswss', 142: 'vpkuhus', 206: 'vpkuwus'}
VMX_VX.update({
    2: 'vmaxub', 4: 'vrlb', 6: 'vcmpequb', 8: 'vmuloub', 14: 'vpkuhum', 66: 'vmaxuh', 68: 'vrlh', 70: 'vcmpequh',
    72: 'vmulouh', 78: 'vpkuwum', 130: 'vmaxuw', 132: 'vrlw', 258: 'vmaxsb', 264: 'vmulosb', 270: 'vpkshus',
    322: 'vmaxsh', 324: 'vslh', 328: 'vmulosh', 334: 'vpkswus', 384: 'vaddcuw', 398: 'vpkshss', 452: 'vsl',
    514: 'vminub', 516: 'vsrb', 518: 'vcmpgtub', 520: 'vmuleub', 576: 'vadduhs', 578: 'vminuh', 580: 'vsrh',
    584: 'vmuleuh', 642: 'vminuw', 646: 'vcmpgtuw', 768: 'vaddsbs', 770: 'vminsb', 772: 'vsrab', 774: 'vcmpgtsb',
    776: 'vmulesb', 782: 'vpkpx', 832: 'vaddshs', 834: 'vminsh', 836: 'vsrah', 838: 'vcmpgtsh', 840: 'vmulesh',
    846: 'vupkhpx', 896: 'vaddsws', 898: 'vminsw', 902: 'vcmpgtsw', 974: 'vupklpx', 1024: 'vsububm', 1026: 'vavgub',
    1030: 'vcmpequb.', 1036: 'vslo', 1090: 'vavguh', 1094: 'vcmpequh.', 1100: 'vsro', 1152: 'vsubuwm', 1154: 'vavguw',
    1408: 'vsubcuw', 1410: 'vavgsw', 1536: 'vsububs', 1542: 'vcmpgtub.', 1544: 'vsum4ubs', 1600: 'vsubuhs',
    1606: 'vcmpgtuh.', 1608: 'vsum4shs', 1664: 'vsubuws', 1670: 'vcmpgtuw.', 1672: 'vsum2sws', 1792: 'vsubsbs',
    1798: 'vcmpgtsb.', 1800: 'vsum4sbs', 1856: 'vsubshs', 1862: 'vcmpgtsh.', 1920: 'vsubsws', 1926: 'vcmpgtsw.',
    1928: 'vsumsws',
})
VMX_VA = {42: 'vsel', 43: 'vperm', 44: 'vsldoi', 46: 'vmaddfp', 47: 'vnmsubfp',
          32: 'vmhaddshs', 33: 'vmhraddshs', 34: 'vmladduhm', 36: 'vmsumubm', 37: 'vmsummbm', 38: 'vmsumuhm', 39: 'vmsumuhs', 40: 'vmsumshm', 41: 'vmsumshs'}
# The VMX128 encodings in the disassembler's order (the first that matches names the word): primary opcode, the bits
# compared, their value, the mnemonic.
VMX128_FORMS = (
    (4, 0x010, 0x010, 'vsldoi128'), (4, 0x7F3, 0x003, 'lvsl128'), (4, 0x7F3, 0x043, 'lvsr128'),
    (4, 0x7F3, 0x083, 'lvewx128'), (4, 0x7F3, 0x0C3, 'lvx128'), (4, 0x7F3, 0x183, 'stvewx128'),
    (4, 0x7F3, 0x1C3, 'stvx128'), (4, 0x7F3, 0x2C3, 'lvxl128'), (4, 0x7F3, 0x3C3, 'stvxl128'),
    (4, 0x7F3, 0x403, 'lvlx128'), (4, 0x7F3, 0x443, 'lvrx128'), (4, 0x7F3, 0x503, 'stvlx128'),
    (4, 0x7F3, 0x543, 'stvrx128'), (4, 0x7F3, 0x603, 'lvlxl128'), (4, 0x7F3, 0x643, 'lvrxl128'),
    (4, 0x7F3, 0x703, 'stvlxl128'), (4, 0x7F3, 0x743, 'stvrxl128'), (5, 0x210, 0x000, 'vperm128'),
    (5, 0x3D0, 0x010, 'vaddfp128'), (5, 0x3D0, 0x050, 'vsubfp128'), (5, 0x3D0, 0x090, 'vmulfp128'),
    (5, 0x3D0, 0x0D0, 'vmaddfp128'), (5, 0x3D0, 0x110, 'vmaddcfp128'), (5, 0x3D0, 0x150, 'vnmsubfp128'),
    (5, 0x3D0, 0x190, 'vmsum3fp128'), (5, 0x3D0, 0x1D0, 'vmsum4fp128'), (5, 0x3D0, 0x200, 'vpkshss128'),
    (5, 0x3D0, 0x210, 'vand128'), (5, 0x3D0, 0x240, 'vpkshus128'), (5, 0x3D0, 0x250, 'vandc128'),
    (5, 0x3D0, 0x280, 'vpkswss128'), (5, 0x3D0, 0x290, 'vnor128'), (5, 0x3D0, 0x2C0, 'vpkswus128'),
    (5, 0x3D0, 0x2D0, 'vor128'), (5, 0x3D0, 0x300, 'vpkuhum128'), (5, 0x3D0, 0x310, 'vxor128'),
    (5, 0x3D0, 0x340, 'vpkuhus128'), (5, 0x3D0, 0x350, 'vsel128'), (5, 0x3D0, 0x380, 'vpkuwum128'),
    (5, 0x3D0, 0x390, 'vslo128'), (5, 0x3D0, 0x3C0, 'vpkuwus128'), (5, 0x3D0, 0x3D0, 'vsro128'),
    (6, 0x630, 0x210, 'vpermwi128'), (6, 0x7F0, 0x230, 'vcfpsxws128'), (6, 0x7F0, 0x270, 'vcfpuxws128'),
    (6, 0x7F0, 0x2B0, 'vcsxwfp128'), (6, 0x7F0, 0x2F0, 'vcuxwfp128'), (6, 0x7F0, 0x330, 'vrfim128'),
    (6, 0x7F0, 0x370, 'vrfin128'), (6, 0x7F0, 0x3B0, 'vrfip128'), (6, 0x7F0, 0x3F0, 'vrfiz128'),
    (6, 0x730, 0x610, 'vpkd3d128'), (6, 0x7F0, 0x630, 'vrefp128'), (6, 0x7F0, 0x670, 'vrsqrtefp128'),
    (6, 0x7F0, 0x6B0, 'vexptefp128'), (6, 0x7F0, 0x6F0, 'vlogefp128'), (6, 0x730, 0x710, 'vrlimi128'),
    (6, 0x7F0, 0x730, 'vspltw128'), (6, 0x7F0, 0x770, 'vspltisw128'), (6, 0x7F0, 0x7F0, 'vupkd3d128'),
    (6, 0x3D0, 0x000, 'vcmpeqfp128'), (6, 0x3D0, 0x040, 'vcmpeqfp128.'), (6, 0x3D0, 0x050, 'vrlw128'),
    (6, 0x3D0, 0x080, 'vcmpgefp128'), (6, 0x3D0, 0x0C0, 'vcmpgefp128.'), (6, 0x3D0, 0x0D0, 'vslw128'),
    (6, 0x3D0, 0x100, 'vcmpgtfp128'), (6, 0x3D0, 0x140, 'vcmpgtfp128.'), (6, 0x3D0, 0x150, 'vsraw128'),
    (6, 0x3D0, 0x180, 'vcmpbfp128'), (6, 0x3D0, 0x1C0, 'vcmpbfp128.'), (6, 0x3D0, 0x1D0, 'vsrw128'),
    (6, 0x3D0, 0x200, 'vcmpequw128'), (6, 0x3D0, 0x240, 'vcmpequw128.'), (6, 0x3D0, 0x280, 'vmaxfp128'),
    (6, 0x3D0, 0x2C0, 'vminfp128'), (6, 0x3D0, 0x300, 'vmrghw128'), (6, 0x3D0, 0x340, 'vmrglw128'),
    (6, 0x3D0, 0x380, 'vupkhsb128'), (6, 0x3D0, 0x3C0, 'vupklsb128'))


# The integer instructions whose statement is one expression of vA, vB and vC (docs/CPU.md, "The vector integer
# family"): an intrinsic, or a function of any360/xdk/ppc_vector_integer.h (integer::).
INTEGER = {
    'vaddsbs': '_mm_adds_epi8({a}, {b})', 'vaddshs': '_mm_adds_epi16({a}, {b})', 'vadduhs': '_mm_adds_epu16({a}, {b})',
    'vaddsws': 'integer::AddsEpi32({a}, {b})', 'vsubsws': 'integer::SubsEpi32({a}, {b})',
    'vsubuws': 'integer::SubsEpu32({a}, {b})', 'vaddcuw': 'integer::CarryEpu32({a}, {b})',
    'vsubcuw': 'integer::NoBorrowEpu32({a}, {b})',
    'vsububm': '_mm_sub_epi8({a}, {b})', 'vsubuwm': '_mm_sub_epi32({a}, {b})', 'vsubsbs': '_mm_subs_epi8({a}, {b})',
    'vsubshs': '_mm_subs_epi16({a}, {b})', 'vsububs': '_mm_subs_epu8({a}, {b})', 'vsubuhs': '_mm_subs_epu16({a}, {b})',
    'vavgub': '_mm_avg_epu8({a}, {b})', 'vavguh': '_mm_avg_epu16({a}, {b})', 'vavguw': 'integer::AvgEpu32({a}, {b})',
    'vavgsw': 'integer::AvgEpi32({a}, {b})',
    'vcmpequb': '_mm_cmpeq_epi8({a}, {b})', 'vcmpequh': '_mm_cmpeq_epi16({a}, {b})',
    'vcmpgtsb': '_mm_cmpgt_epi8({a}, {b})', 'vcmpgtsh': '_mm_cmpgt_epi16({a}, {b})', 'vcmpgtsw': '_mm_cmpgt_epi32({a}, {b})',
    'vcmpgtub': 'integer::CmpgtEpu8({a}, {b})', 'vcmpgtuh': 'integer::CmpgtEpu16({a}, {b})',
    'vcmpgtuw': 'integer::CmpgtEpu32({a}, {b})',
    'vmaxub': '_mm_max_epu8({a}, {b})', 'vmaxuh': '_mm_max_epu16({a}, {b})', 'vmaxuw': '_mm_max_epu32({a}, {b})',
    'vmaxsb': '_mm_max_epi8({a}, {b})', 'vmaxsh': '_mm_max_epi16({a}, {b})',
    'vminub': '_mm_min_epu8({a}, {b})', 'vminuh': '_mm_min_epu16({a}, {b})', 'vminuw': '_mm_min_epu32({a}, {b})',
    'vminsb': '_mm_min_epi8({a}, {b})', 'vminsh': '_mm_min_epi16({a}, {b})', 'vminsw': '_mm_min_epi32({a}, {b})',
    'vpkshss': '_mm_packs_epi16({b}, {a})', 'vpkshus': '_mm_packus_epi16({b}, {a})', 'vpkswus': '_mm_packus_epi32({b}, {a})',
    'vslo': 'integer::Vslo({a}, {b})', 'vsro': 'integer::Vsro({a}, {b})', 'vsl': 'integer::Vsl({a}, {b})',
}
INTEGER.update({f'v{n}': f'integer::V{n}({{a}}, {{b}})' for n in (
    'rlb rlh rlw slh srb srh srab srah pkuhum pkuwum pkpx mulesb mulosb muleub muloub mulesh mulosh muleuh mulouh '
    'sum4ubs sum4sbs sum4shs sum2sws sumsws').split()})
INTEGER.update({f'v{n}': f'integer::V{n}({{b}})' for n in ('upkhpx', 'upklpx')})
INTEGER.update({f'v{n}': f'integer::V{n}({{a}}, {{b}}, {{c}})' for n in (
    'mhaddshs mhraddshs mladduhm msumubm msummbm msumuhm msumuhs msumshm msumshs').split()})
# Not switched on: other statements for instructions translated below, for the benchmark (tools/instruction_bench.py).
INTEGER_CANDIDATES = {'vslb': 'integer::Vslb({a}, {b})', 'vsrw': '_mm_srlv_epi32({a}, _mm_and_si128({b}, _mm_set1_epi32(31)))',
                      'vsraw': '_mm_srav_epi32({a}, _mm_and_si128({b}, _mm_set1_epi32(31)))'}


def vector_form(w):
    """A vector word's mnemonic and operand layout (X: lvx and the like, X128: lvx128 and the like, VX, VA: VMX's,
    128: VMX128's split register fields), None when it is none of those named here. On primary opcode 4, VMX's own
    forms come first: VA (extended opcode 32-47 in the low six bits), then VX (the low six bits even, 0-14)."""
    op = w >> 26
    if op == 31:
        name = VECTOR_X.get((w >> 1) & 0x3FF)
        return (name, 'X') if name else None
    if op == 4:
        if 32 <= w & 0x3F <= 47:
            name = VMX_VA.get(w & 0x3F)
            return (name, 'VA') if name else None
        if not w & 0x31:
            name = VMX_VX.get(w & 0x7FF)
            return (name, 'VX') if name else None
    for form_op, mask, value, name in VMX128_FORMS:
        if form_op == op and w & mask == value:
            return name, 'X128' if op == 4 and mask == 0x7F3 else '128'
    return None


def console(base, vmx128, d, a, b, c):
    """The value of vD for the instructions whose result on the console (docs/VMX_FLOAT.md) is not the one of
    ReXGlue's statements (any360/xdk/ppc_console_vmx.h), None for the others. a, b, c, d: the registers' values."""
    if base in ('vaddfp', 'vsubfp', 'vmulfp', 'vmaxfp', 'vminfp', 'vcmpbfp'):
        return f'console::V{base[1:]}({a}, {b})'
    if base in ('vmaddfp', 'vnmsubfp'):
        return f'console::V{base[1:]}({a}, {b}, {d})' if vmx128 else f'console::V{base[1:]}({a}, {c}, {b})'
    if base == 'vmaddcfp':
        return f'console::Vmaddfp({a}, {d}, {b})'
    if base == 'vrsqrtefp':
        return f'console::Vrsqrtefp({b})'
    if base == 'vexptefp':
        return f'Vexptefp(console::VexptefpOperand({b}))'
    if base == 'vlogefp':
        return f'console::Vlogefp(Vlogefp({b}), {b})'
    return None


def decode(instr):
    w, op, rd, ra, rb, imm, rc = instr.fields
    if op in (4, 5, 6) or (op == 31 and (w >> 1) & 0x3FF in VECTOR_X):
        return vector(instr)
    return None


def vector(instr):
    """A VMX or VMX128 instruction (primary opcodes 4, 5, 6 and the vector loads and stores of 31), as the
    recompiled code has it: the guest vector's 16 bytes reversed in the host register (guest element i in host
    lane 3 - i), loads and stores shuffling with VectorMaskL."""
    w = instr.word
    op = w >> 26
    found = vector_form(w)
    if found is None:
        raise Unsupported(f'vector opcode {op} word {w & 0x3FFFFFF:07X}')
    name, form = found
    if form == 'X':
        vd, ra, rb = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
    elif form == 'X128':
        vd, ra, rb = ((w << 3) & 0x60) | ((w >> 21) & 31), (w >> 16) & 31, (w >> 11) & 31
    if form in ('X', 'X128'):
        instr.mnemonic, instr.operands = name, (f'v{vd}', f'r{ra}', f'r{rb}')
        return vector_memory(name, vd, ra, rb)
    if form in ('VX', 'VA'):
        vd, va, vb, vc = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31
    else:
        vd = ((w << 3) & 0x60) | ((w >> 21) & 31)
        va = ((w >> 4) & 0x40) | (w & 0x20) | ((w >> 16) & 31)
        vb = ((w << 5) & 0x60) | ((w >> 11) & 31)
        vc = (w >> 6) & 7
    uimm = (w >> 16) & 31
    record = name.endswith('.')
    base = name.rstrip('.')
    base = base[:-3] if base.endswith('128') else base
    v = lambda n: f'ctx.v{n}'
    si = lambda n, field='u8': f'_mm_load_si128((__m128i*){v(n)}.{field})'
    ps = lambda n: f'_mm_load_ps({v(n)}.f32)'
    store_si = lambda n, value, field='u8': [f'_mm_store_si128((__m128i*){v(n)}.{field}, {value});']
    store_ps = lambda n, value: [f'_mm_store_ps({v(n)}.f32, {value});']
    operands = (f'v{vd}', f'v{va}', f'v{vb}')
    settled = None if common.REFERENCE_RULES else console(base, form == '128', ps(vd), ps(va), ps(vb), ps(vc))
    if settled is not None:
        instr.vmx = True
        if form == 'VA':
            operands = (f'v{vd}', f'v{va}', f'v{vc}', f'v{vb}')
        elif base in ('vmaddfp', 'vnmsubfp'):
            operands = (f'v{vd}', f'v{va}', f'v{vb}', f'v{vd}')
        elif base == 'vmaddcfp':
            operands = (f'v{vd}', f'v{va}', f'v{vd}', f'v{vb}')
        elif base in ('vexptefp', 'vlogefp'):
            operands = (f'v{vd}', f'v{vb}')
        code = store_ps(vd, settled)
        if base == 'vcmpbfp' and record:
            # cr6: 0b00, every element within its bounds, 0.
            code.append(f'ctx.cr6.lt = 0; ctx.cr6.gt = 0; ctx.cr6.eq = _mm_testz_si128({si(vd)}, {si(vd)}); ctx.cr6.so = 0;')
            record = False
    elif base in INTEGER:
        if form == 'VA':
            operands = (f'v{vd}', f'v{va}', f'v{vb}', f'v{vc}')
        elif base.startswith('vupk'):
            operands = (f'v{vd}', f'v{vb}')
        code = store_si(vd, INTEGER[base].format(a=si(va), b=si(vb), c=si(vc)))
        if record and not base.endswith('w'):
            code.append(f'ctx.cr6.setFromMask({si(vd)}, 0xFFFF);')
            record = False
    elif base in ('vaddfp', 'vsubfp', 'vmulfp'):
        instr.vmx = True
        code = store_ps(vd, f'_mm_{base[1:4]}_ps({ps(va)}, {ps(vb)})')
    elif name in ('vmaddfp', 'vnmsubfp'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{va}', f'v{vc}', f'v{vb}')
        code = store_ps(vd, f'{"Vmaddfp" if name == "vmaddfp" else "Vnmsubfp"}({ps(va)}, {ps(vc)}, {ps(vb)})')
    elif name in ('vmaddfp128', 'vnmsubfp128'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{va}', f'v{vb}', f'v{vd}')
        code = store_ps(vd, f'{"Vmaddfp" if base == "vmaddfp" else "Vnmsubfp"}({ps(va)}, {ps(vb)}, {ps(vd)})')
    elif name == 'vmaddcfp128':
        instr.vmx = True
        operands = (f'v{vd}', f'v{va}', f'v{vd}', f'v{vb}')
        code = store_ps(vd, f'Vmaddfp({ps(va)}, {ps(vd)}, {ps(vb)})')
    elif base in ('vmsum3fp', 'vmsum4fp'):
        instr.vmx = True
        code = store_ps(vd, f'{"Vmsum3fp" if base == "vmsum3fp" else "Vmsum4fp"}({ps(va)}, {ps(vb)})')
    elif name in ('vcfsx', 'vcsxwfp128'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{vb}', str(uimm))
        converted = f'_mm_cvtepi32_ps({si(vb, "u32")})'
        if uimm:
            scale = struct.unpack('<I', struct.pack('<f', 2.0 ** -uimm))[0]
            converted = f'_mm_mul_ps({converted}, _mm_castsi128_ps(_mm_set1_epi32(int(0x{scale:X}))))'
        code = store_ps(vd, converted)
    elif base in ('vor', 'vxor'):
        if va == vb:
            code = store_si(vd, si(va) if base == 'vor' else '_mm_setzero_si128()')
        else:
            code = store_si(vd, f'_mm_{base[1:]}_si128({si(va)}, {si(vb)})')
    elif base == 'vand':
        code = store_si(vd, f'_mm_and_si128({si(va)}, {si(vb)})')
    elif base == 'vandc':
        code = store_si(vd, f'_mm_andnot_si128({si(vb)}, {si(va)})')
    elif base == 'vnor':
        code = store_si(vd, f'_mm_xor_si128(_mm_or_si128({si(va)}, {si(vb)}), _mm_set1_epi32(-1))')
    elif base == 'vsel':
        mask = vc if name == 'vsel' else vd
        operands = (f'v{vd}', f'v{va}', f'v{vb}', f'v{mask}')
        code = store_si(vd, f'_mm_or_si128(_mm_andnot_si128({si(mask)}, {si(va)}), _mm_and_si128({si(mask)}, {si(vb)}))')
    elif base in ('vmrghw', 'vmrglw'):
        half = 'hi' if base == 'vmrghw' else 'lo'
        code = store_si(vd, f'_mm_unpack{half}_epi32({si(vb, "u32")}, {si(va, "u32")})', 'u32')
    elif base == 'vspltw':
        if uimm > 3:
            raise Unsupported(f'{name} element {uimm}')
        operands = (f'v{vd}', f'v{vb}', str(uimm))
        perm = (3 - uimm) * 0x55
        code = store_si(vd, f'_mm_shuffle_epi32({si(vb, "u32")}, 0x{perm:X})', 'u32')
    elif base == 'vspltisw':
        value = uimm - 32 if uimm & 0x10 else uimm
        operands = (f'v{vd}', str(value))
        code = store_si(vd, f'_mm_set1_epi32(int(0x{value & 0xFFFFFFFF:X}))', 'u32')
    elif name == 'vpermwi128':
        control = ((w >> 1) & 0xE0) | ((w >> 16) & 31)
        operands = (f'v{vd}', f'v{vb}', str(control))
        perm = sum((3 - ((control >> (2 * k)) & 3)) << (2 * k) for k in range(4))
        code = store_si(vd, f'_mm_shuffle_epi32({si(vb, "u32")}, 0x{perm:X})', 'u32')
    elif name == 'vrlimi128':
        rotate = (w >> 6) & 3
        if uimm > 15:
            raise Unsupported(f'vrlimi128 mask {uimm}')
        operands = (f'v{vd}', f'v{vb}', str(uimm), str(rotate))
        shuffle = (0xE4, 0x93, 0x4E, 0x39)[rotate]
        code = store_ps(vd, f'_mm_blend_ps({ps(vd)}, PermutePs<{shuffle}>({ps(vb)}), {uimm})')
    elif base == 'vsldoi':
        shift = (w >> 6) & 15
        operands = (f'v{vd}', f'v{va}', f'v{vb}', str(shift))
        code = store_si(vd, f'_mm_alignr_epi8({si(va)}, {si(vb)}, {16 - shift})')
    elif base == 'vperm':
        operands = (f'v{vd}', f'v{va}', f'v{vb}', f'v{vc}')
        code = store_si(vd, f'PermEpi8({si(va)}, {si(vb)}, {si(vc)})')
    elif name in ('vspltisb', 'vspltish'):
        value = uimm - 32 if uimm & 0x10 else uimm
        operands = (f'v{vd}', str(value))
        if name == 'vspltisb':
            code = store_si(vd, f'_mm_set1_epi8(char(0x{value & 0xFF:X}))')
        else:
            code = store_si(vd, f'_mm_set1_epi16(short(0x{value & 0xFFFF:X}))', 's16')
    elif base in ('vrefp', 'vrsqrtefp'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{vb}')
        value = f'_mm_div_ps(_mm_set1_ps(1), {ps(vb)})' if base == 'vrefp' else f'Vrsqrtefp({ps(vb)})'
        code = store_ps(vd, value)
    elif base in ('vmaxfp', 'vminfp'):
        instr.vmx = True
        code = store_ps(vd, f'_mm_{base[1:4]}_ps({ps(va)}, {ps(vb)})')
    elif base == 'vslw':
        code = [f'{{ __m128i a = {si(va)}; __m128i b = {si(vb)}; '
                f'__m128i shift = _mm_and_si128(b, _mm_set1_epi32(0x1F)); '
                f'_mm_store_si128((__m128i*){v(vd)}.u8, SllvEpi32(a, shift)); }}']
    elif base in ('vsrw', 'vsraw'):
        field = 'u32' if base == 'vsrw' else 's32'
        code = [f'{v(vd)}.{field}[{i}] = {v(va)}.{field}[{i}] >> ({v(vb)}.u8[{i * 4}] & 0x1F);' for i in range(4)]
    elif name in ('vcfux', 'vcuxwfp128'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{vb}', str(uimm))
        converted = f'CvtEpu32Ps({si(vb, "u32")})'
        if uimm:
            scale = struct.unpack('<I', struct.pack('<f', 2.0 ** -uimm))[0]
            converted = f'_mm_mul_ps({converted}, _mm_castsi128_ps(_mm_set1_epi32(int(0x{scale:X}))))'
        code = store_ps(vd, converted)
    elif name in ('vctsxs', 'vcfpsxws128'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{vb}', str(uimm))
        value = f'_mm_mul_ps({ps(vb)}, _mm_set1_ps({1 << uimm}))' if uimm else ps(vb)
        code = store_si(vd, f'Vctsxs({value})', 's32')
    elif name == 'vupkd3d128':
        operands = (f'v{vd}', f'v{vb}', str(uimm))
        code = unpack_d3d(vd, vb, uimm >> 2)
    elif base in ('vcmpeqfp', 'vcmpgefp', 'vcmpgtfp'):
        instr.vmx = True
        code = store_ps(vd, f'_mm_cmp{base[4:6]}_ps({ps(va)}, {ps(vb)})')
    elif base == 'vcmpequw':
        code = store_si(vd, f'_mm_cmpeq_epi32({si(va, "u32")}, {si(vb, "u32")})')
    elif base == 'vcmpbfp':
        instr.vmx = True
        sign = '_mm_castsi128_ps(_mm_set1_epi32(int(0x80000000)))'
        code = [f'_mm_store_ps(vTemp.f32, _mm_and_ps(_mm_cmpgt_ps({ps(va)}, {ps(vb)}), {sign}));',
                f'_mm_store_ps({v(vd)}.f32, _mm_and_ps(_mm_cmplt_ps({ps(va)}, _mm_xor_ps({ps(vb)}, {sign})), '
                f'_mm_castsi128_ps(_mm_set1_epi32(int(0x40000000)))));',
                f'_mm_store_ps({v(vd)}.f32, _mm_or_ps(_mm_load_ps(vTemp.f32), {ps(vd)}));']
        if record:
            code.append(f'ctx.cr6.setFromMask(_mm_castsi128_ps(_mm_or_si128(_mm_load_si128((__m128i*){v(vd)}.f32), '
                        f'_mm_slli_epi32(_mm_load_si128((__m128i*){v(vd)}.f32), 1))), 0xF);')
            record = False
    elif base == 'vslb':
        code = [f'{{ __m128i a = {si(va)}; __m128i b = {si(vb)}; '
                f'__m128i shift = _mm_and_si128(b, _mm_set1_epi8(0x7)); '
                f'_mm_store_si128((__m128i*){v(vd)}.u8, SllvEpi8(a, shift)); }}']
    elif name in ('vctuxs', 'vcfpuxws128'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{vb}', str(uimm))
        value = f'_mm_mul_ps({ps(vb)}, _mm_set1_ps({1 << uimm}))' if uimm else ps(vb)
        code = store_si(vd, f'Vctuxs({value})', 'u32')
    elif name == 'vpkd3d128':
        instr.vmx = True
        form, mask, shift = (w >> 18) & 7, (w >> 16) & 3, (w >> 6) & 3
        operands = (f'v{vd}', f'v{vb}', str(form), str(mask), str(shift))
        code = pack_d3d(vd, vb, form, mask, shift)
    elif name in ('vaddubm', 'vadduhm', 'vadduwm', 'vsubuhm', 'vaddubs', 'vmaxsw'):
        op, field = {'vaddubm': ('add_epi8', 'u8'), 'vadduhm': ('add_epi16', 'u16'), 'vadduwm': ('add_epi32', 'u32'),
                     'vsubuhm': ('sub_epi16', 'u16'), 'vaddubs': ('adds_epu8', 'u8'),
                     'vmaxsw': ('max_epi32', 's32')}[name]
        code = store_si(vd, f'_mm_{op}({si(va, field)}, {si(vb, field)})', field)
    elif name in ('vadduws', 'vavgsb', 'vavgsh', 'vcmpgtuh'):
        helper, field = {'vadduws': ('AddsEpu32', 'u32'), 'vavgsb': ('AvgEpi8', 'u8'), 'vavgsh': ('AvgEpi16', 'u16'),
                         'vcmpgtuh': ('CmpgtEpu16', 'u16')}[name]
        code = store_si(vd, f'{helper}({si(va, field)}, {si(vb, field)})', field)
    elif name in ('vmrghb', 'vmrghh', 'vmrglb', 'vmrglh'):
        half, width = ('hi' if name[4] == 'h' else 'lo'), ('epi8' if name[5] == 'b' else 'epi16')
        code = store_si(vd, f'_mm_unpack{half}_{width}({si(vb)}, {si(va)})')
    elif name in ('vspltb', 'vsplth'):
        operands = (f'v{vd}', f'v{vb}', str(uimm))
        if name == 'vspltb':
            mask = f'_mm_set1_epi8(char(0x{15 - (uimm & 15):X}))'
        else:
            k = 7 - (uimm & 7)
            mask = f'_mm_set1_epi16(short(0x{((2 * k + 1) << 8) | (2 * k):X}))'
        code = store_si(vd, f'_mm_shuffle_epi8({si(vb)}, {mask})')
    elif base in ('vupkhsb', 'vupkhsh', 'vupklsb', 'vupklsh'):
        operands = (f'v{vd}', f'v{vb}')
        halves = base.endswith('h') or (name.endswith('128') and va == 96)
        if name.endswith('128'):
            operands = (f'v{vd}', f'v{vb}', f'v{va}')
        source = si(vb) if base[4] == 'l' else f'_mm_unpackhi_epi64({si(vb)}, {si(vb)})'
        code = store_si(vd, f'_mm_cvtepi{"16_epi32" if halves else "8_epi16"}({source})')
    elif name == 'vsr':
        code = store_si(vd, f'Vsr({si(va)}, {si(vb)})')
    elif base in ('vrfin', 'vrfiz', 'vrfip', 'vrfim'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{vb}')
        mode = {'vrfin': 'NEAREST_INT', 'vrfiz': 'ZERO', 'vrfip': 'POS_INF', 'vrfim': 'NEG_INF'}[base]
        code = store_ps(vd, f'_mm_round_ps({ps(vb)}, _MM_FROUND_TO_{mode} | _MM_FROUND_NO_EXC)')
    elif base in ('vexptefp', 'vlogefp'):
        instr.vmx = True
        operands = (f'v{vd}', f'v{vb}')
        code = store_ps(vd, f'{"Vexptefp" if base == "vexptefp" else "Vlogefp"}({ps(vb)})')
    elif base == 'vpkswss':
        code = store_si(vd, f'_mm_packs_epi32({si(vb, "s32")}, {si(va, "s32")})', 's16')
    elif base in ('vpkuhus', 'vpkuwus'):
        if base == 'vpkuhus':
            clamp = lambda n: f'_mm_min_epu16({si(n, "u16")}, _mm_set1_epi16(0xFF))'
            code = store_si(vd, f'_mm_packus_epi16({clamp(vb)}, {clamp(va)})')
        else:
            clamp = lambda n: f'_mm_min_epu32({si(n, "u32")}, _mm_set1_epi32(0xFFFF))'
            code = store_si(vd, f'_mm_packus_epi32({clamp(vb)}, {clamp(va)})', 'u16')
    else:
        raise Unsupported(f'vector {name}')
    if record and base.startswith('vcmp'):
        code.append(f'ctx.cr6.setFromMask(_mm_load_ps({v(vd)}.f32), 0xF);')
    instr.mnemonic, instr.operands = name, operands
    return code


def pack_d3d(vd, vd_source, form, mask, shift):
    """vpkd3d128: vB packed into a D3D vertex format, through vTemp and temp, into word `shift` of vD (or its
    halfwords): 0 a D3DCOLOR (each element clamped to [3.0, 3.0 + 255 * 2^-22], its low byte; mask 2 or 3 also
    clears the next word), 1 two shorts, 4 four shorts (3.0 + x, x the exact difference saturated to +-32767), 2 a 2:10:10:10 word, 3 two
    GPU halves, 5 four (no denormal, truncated, saturated); a pack of 3, 4 or 5 into its own source reads a copy."""
    d, b = f'ctx.v{vd}', f'ctx.v{vd_source}'
    copy = vd == vd_source and form in (3, 4, 5)
    source = 'vSrc' if copy else b
    code = [f'{{ const auto vSrc = {b};'] if copy else []
    def short(element):
        return [f'temp.s64 = int64_t({element}) - 0x40400000;',
                'temp.s32 = temp.s64 > 32767 ? 32767 : (temp.s64 < -32767 ? -32767 : int32_t(temp.s64));']

    def half(destination, source_index):
        return [f'temp.u32 = {source}.u32[{source_index}] & 0x7FFFFFFF;',
                f'{d}.u16[{destination}] = uint16_t(((temp.u32 >= 0x47FFE000u) ? 0x7FFFu : ((temp.u32 < 0x38800000u) '
                f'? 0u : (((temp.u32 + 0xC8000000u) >> 13) & 0x7FFFu))) | (({source}.u32[{source_index}] & '
                f'0x80000000u) >> 16));']

    if form == 0:
        for i, index in enumerate((3, 0, 1, 2)):
            code += [f'vTemp.u32[{i}] = 0x404000FF;',
                     f'vTemp.f32[{i}] = !({b}.f32[{i}] >= 3.0f) ? 3.0f : ({b}.f32[{i}] > vTemp.f32[{i}] ? '
                     f'vTemp.f32[{i}] : {b}.f32[{i}]);',
                     f'temp.u32 {"" if i == 0 else "|"}= uint32_t(vTemp.u8[{i * 4}]) << {index * 8};']
        if mask == 3 and shift == 3:
            code.append(f'{d}.u32[0] = 0;')
        else:
            code.append(f'{d}.u32[{shift}] = temp.u32;')
            if mask >= 2 and shift < 3:
                code.append(f'{d}.u32[{shift + 1}] = 0;')
    elif form == 1:
        code += short(f'{b}.s32[3]') + ['vTemp.u32[0] = uint32_t(uint16_t(temp.s32)) << 16;']
        code += short(f'{b}.s32[2]') + ['vTemp.u32[0] |= uint16_t(temp.s32);', f'{d}.u32[{shift}] = vTemp.u32[0];']
    elif form == 2:
        code.append('vTemp.u32[0] = 0;')
        for index, position, low, high, width in ((3, 0, 'Min10', 'Max10', '0x3FF'), (2, 10, 'Min10', 'Max10', '0x3FF'),
                                                  (1, 20, 'Min10', 'Max10', '0x3FF'), (0, 30, 'Min2', 'Max2', '0x3')):
            code.append(f'temp.f32 = {b}.f32[{index}] < kPack2101010_{low} ? kPack2101010_{low} : ({b}.f32[{index}] > '
                        f'kPack2101010_{high} ? kPack2101010_{high} : {b}.f32[{index}]);')
            code.append(f'vTemp.u32[0] = temp.u32 & {width};' if position == 0 else
                        f'vTemp.u32[0] |= (temp.u32 & {width}) << {position};')
        code.append(f'{d}.u32[{shift}] = vTemp.u32[0];')
    elif form in (3, 5):
        for i in range(2 if form == 3 else 4):
            code += half(((1 if form == 3 else 3) - i) + 2 * shift, 3 - i)
    elif form == 4:
        for i in range(4):
            code += short(f'{source}.s32[{3 - i}]') + [f'{d}.u16[{(3 - i) + 2 * shift}] = uint16_t(temp.s32);']
    else:
        raise Unsupported(f'vpkd3d128 format {form}')
    return code + (['}'] if copy else [])


def unpack_d3d(vd, vb, form):
    """vupkd3d128: a D3D vertex format unpacked into vD, through vTemp and temp: 0 a D3DCOLOR (each byte as the low
    mantissa of 1.0), 1 two shorts as 3.0 + x (then 0, 1), 2 a 2:10:10:10 word (3.0 + x, 1.0 + w), 3 two halves (then
    0, 1), 5 four halves."""
    d, b = f'ctx.v{vd}', f'ctx.v{vb}'
    half = ['vTemp.u32[0] = ((temp.u32 & 0x8000) << 16) | (((temp.u32 & 0x7C00) + 0x1C000) << 13) | '
            '((temp.u32 & 0x03FF) << 13);',
            'if ((temp.u32 & 0x7C00) == 0) vTemp.u32[0] = (temp.u32 & 0x8000) << 16;']
    if form == 0:
        return ([f'vTemp.u32[{i}] = {b}.u8[{index}] | 0x3F800000;' for i, index in enumerate((3, 0, 1, 2))]
                + [f'{d} = vTemp;'])
    if form == 1:
        code = []
        for i in range(2):
            code += ['temp.f32 = 3.0f;', f'temp.s32 += {b}.s16[{1 - i}];', f'vTemp.f32[{3 - i}] = temp.f32;']
        return code + ['vTemp.f32[1] = 0.0f;', 'vTemp.f32[0] = 1.0f;', f'{d} = vTemp;']
    if form == 2:
        return [f'temp.s32 = ({b}.s32[0] << 22) >> 22;',
                'vTemp.s32[0] = temp.s32 == -512 ? 0x7FC00000 : (temp.s32 + 0x40400000);',
                f'{d}.u32[3] = vTemp.u32[0];',
                f'temp.s32 = ({b}.s32[0] << 12) >> 22;', 'vTemp.s32[0] = temp.s32 + 0x40400000;',
                f'{d}.u32[2] = vTemp.u32[0];',
                f'temp.s32 = ({b}.s32[0] << 2) >> 22;', 'vTemp.s32[0] = temp.s32 + 0x40400000;',
                f'{d}.u32[1] = vTemp.u32[0];',
                f'vTemp.u32[0] = ({b}.u32[0] >> 30) | 0x3F800000;', f'{d}.u32[0] = vTemp.u32[0];']
    if form in (3, 5):
        code = []
        for i in range(2 if form == 3 else 4):
            code += [f'temp.u32 = {b}.u16[{(1 if form == 3 else 3) - i}];'] + half
            code += [f'{d}.u32[{3 - i}] = vTemp.u32[0];']
        if form == 3:
            code += [f'{d}.f32[1] = 0.0f;', f'{d}.f32[0] = 1.0f;']
        return code
    raise Unsupported(f'vupkd3d128 format {form}')


def store_partial(v, left):
    """stvlx: the vector's first bytes from ea to its block's end; stvrx: its last bytes from the block's start to ea.
    Exactly those bytes, by two overlapping stores of the largest size they hold."""
    code = [f'{{ const auto lanes = {v};', 'const uint32_t n = ' + ('16 - (ea & 0xF);' if left else 'ea & 0xF;')]
    first = 'ea' if left else 'ea - n'
    for size, bits in ((8, 64), (4, 32), (2, 16)):
        far = '16 - n' if left else f'n - {size}'
        near = f'lanes.u{bits}[{128 // bits - 1 if left else 0}]'
        copy = f'uint{bits}_t part; __builtin_memcpy(&part, lanes.u8 + {far}, {size});'
        if left:
            stores = f'Store{bits}(base, ea, {near}); Store{bits}(base, ea + n - {size}, part);'
        else:
            stores = f'Store{bits}(base, {first}, part); Store{bits}(base, ea - {size}, {near});'
        code.append(f'{"" if size == 8 else "else "}if (n >= {size}) {{ {copy} {stores} }}')
    code.append(f'else if (n) Store8(base, {first}, lanes.u8[{15 if left else 0}]); }}')
    return code


def vector_memory(mnemonic, vd, ra, rb):
    """A vector load or store: lvx / stvx at the 16-byte block, lvlx / lvrx the bytes before and after an unaligned
    address, stvewx one word, stvlx the bytes up to the block's end."""
    v = f'ctx.v{vd}'
    name = mnemonic[:-3] if mnemonic.endswith('128') else mnemonic
    if name in ('lvebx', 'lvehx', 'lvewx'):
        name = 'lvx'  # the element's block: the manual leaves the other elements undefined
    elif name.endswith('xl'):
        name = name[:-1]  # the hint that the block is not used again
    index = f'ctx.r{rb}.u32' if ra == 0 else f'ctx.r{ra}.u32 + ctx.r{rb}.u32'
    if name in ('lvx', 'stvx'):
        block = 'Raw(base, ea)'
        if name == 'lvx':
            move = (f'_mm_store_si128((__m128i*){v}.u8, ShuffleEpi8(_mm_load_si128((__m128i*){block}), '
                    f'_mm_load_si128((__m128i*)VectorMaskL)));')
        else:
            move = (f'_mm_store_si128((__m128i*){block}, ShuffleEpi8(_mm_load_si128((__m128i*){v}.u8), '
                    f'_mm_load_si128((__m128i*)VectorMaskL)));')
        return [f'ea = ({index}) & ~0xF;', move]
    if name == 'lvlx':
        return [f'ea = {index};', f'_mm_store_si128((__m128i*){v}.u8, ShuffleEpi8(_mm_load_si128((__m128i*)'
                f'Raw(base, ea & ~0xF)), _mm_load_si128((__m128i*)&VectorMaskL[(ea & 0xF) * 16])));']
    if name == 'lvrx':
        return [f'ea = {index};', f'_mm_store_si128((__m128i*){v}.u8, ea & 0xF ? ShuffleEpi8(_mm_load_si128('
                f'(__m128i*)Raw(base, ea & ~0xF)), _mm_load_si128((__m128i*)&VectorMaskR[(ea & 0xF) * 16])) : '
                f'_mm_setzero_si128());']
    if name == 'stvewx':
        return [f'ea = ({index}) & ~0x3;', f'Store32(base, ea, {v}.u32[3 - ((ea & 0xF) >> 2)]);']
    if name == 'stvebx':
        return [f'ea = {index};', f'Store8(base, ea, {v}.u8[15 - (ea & 0xF)]);']
    if name == 'stvehx':
        return [f'ea = ({index}) & ~0x1;', f'Store16(base, ea, {v}.u16[7 - ((ea & 0xF) >> 1)]);']
    if name in ('stvlx', 'stvrx'):
        return [f'ea = {index};', *store_partial(v, name == 'stvlx')]
    if name in ('lvsl', 'lvsr'):
        table = 'VectorShiftTableL' if name == 'lvsl' else 'VectorShiftTableR'
        return [f'ea = {index};', f'_mm_store_si128((__m128i*){v}.u8, _mm_load_si128((__m128i*)&{table}[(ea & 0xF) * 16]));']
    raise Unsupported(f'vector {mnemonic}')
