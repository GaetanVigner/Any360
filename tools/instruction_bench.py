#!/usr/bin/env python3
"""One PowerPC instruction at a time, three ways: what layer/cpu/tests/cpu_instruction_tests.cpp compares and
cpu_instruction_bench.cpp times. For each mnemonic of layer/cpu/tests/rexglue_statements.json (a word and ReXGlue's
statements for it) this writes, in <folder>:
- cpu_instruction_<form>.cpp for the forms rexglue (those statements), any360 (tools/ppc_translate.py's of the same
  word) and hand (HAND: the shortest exact x86-64-v3 sequence written by hand), each instruction alone and in blocks of
  64 and 128 with a compiler barrier between two, so that each reads its registers from the context and writes them
  back, as at the edges of the titles' blocks;
- cpu_instruction_tables.h: the rows (the word, its operands, the registers a memory access needs), and the
  differences of layer/cpu/tests/isa_differences.json as float_reference.h's conditions.

  python -I tools/instruction_bench.py --out <folder>
  python -I tools/instruction_bench.py --count <llvm-objdump> <object of each form>...   (machine instructions of one)
"""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from ppc import vector  # noqa: E402
from ppc.common import Unsupported  # noqa: E402
from ppc.instruction import Instruction  # noqa: E402

TESTS = ROOT / 'layer' / 'cpu' / 'tests'
FORMS = ('rexglue', 'any360', 'hand')
REPEATS = (64, 128)
# Left out: what leaves the statements (a branch, a call), calls the runtime (its lock, its clock, a trap), orders memory only, or changes the host's rounding (status_words adds the FPSCR forms, which do; the bench restores it).
HOOKS = re.compile(r'GLOBAL_LOCK|TIMEBASE|TRAP|trap|atomic_thread_fence|_MM_LOAD|_MM_STORE|storeFromGuest|loadFromHost|'
                   r'IMPORT|INDIRECT|\bgoto\b|\breturn\b|\(ctx, base')
MEMORY = re.compile(r'REX_(LOAD|STORE|RAW)|\bLoad\d|\bStore\d|\bRaw\(')
SCRATCH = 0x10000  # the guest address a memory access's base register holds


def fpr(d, value):
    return f'ctx.f{d}.f64 = {value};'


def nan_checked(d, operation, operands):
    """The host's operation, one unordered compare of its result with itself, and the console's NaN out of line."""
    return ['double r;', operation, f'if (__builtin_expect(r != r, 0)) r = console::NanOf({operands});', fpr(d, 'r')]


def hand_fused_single(d, a, b, c, subtract, negate):
    """Rounded once by the single-precision unit: the operands of a single-precision operation are singles."""
    b_text = f'{"-" if subtract else ""}float(ctx.f{b}.f64)'
    return [f'float r = __builtin_fmaf(float(ctx.f{a}.f64), float(ctx.f{c}.f64), {b_text});',
            f'double wide = {"-" if negate else ""}double(r);',
            f'if (__builtin_expect(r != r, 0)) wide = double(float(console::NanOf(ctx.f{a}.f64, ctx.f{b}.f64, ctx.f{c}.f64)));',
            fpr(d, 'wide')]


def hand_stfs(d, address):
    """The bits cut, in the integer unit; a denormal single or a zero out of line."""
    return [f'const uint64_t bits = ctx.f{d}.u64; const uint32_t e = uint32_t(bits >> 52) & 0x7FF;',
            'uint32_t w = uint32_t(bits >> 32 & 0xC0000000u) | uint32_t(bits >> 29 & 0x3FFFFFFFu);',
            f'if (__builtin_expect(e <= 896, 0)) w = console::TruncatedSingle(ctx.f{d}.f64);', f'Store32(base, {address}, w);']


def hand(mnemonic, word):
    """The hand-written statements of a word, None when the family has none yet."""
    d, a, b, c = (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31, (word >> 6) & 31
    simd = {'fadd': ('vaddsd', a, b), 'fsub': ('vsubsd', a, b), 'fdiv': ('vdivsd', a, b), 'fmul': ('vmulsd', a, c)}
    if mnemonic in simd:
        op, x, y = simd[mnemonic]
        return nan_checked(d, f'__asm__("{op} %2, %1, %0" : "=x"(r) : "x"(ctx.f{x}.f64), "m"(ctx.f{y}.f64));',
                           f'ctx.f{x}.f64, ctx.f{y}.f64, ctx.f{y}.f64')
    if mnemonic[:-1] in simd and mnemonic[-1] == 's':
        op, x, y = simd[mnemonic[:-1]]
        return ['float s; double wide;',
                f'__asm__("vcvtsd2ss %1, %0, %0" : "=x"(s) : "m"(ctx.f{x}.f64));',
                f'{{ float t; __asm__("vcvtsd2ss %1, %0, %0" : "=x"(t) : "m"(ctx.f{y}.f64));',
                f'__asm__("{op[:-1]}s %1, %0, %0" : "+x"(s) : "x"(t)); }}', 'wide = double(s);',
                f'if (__builtin_expect(s != s, 0)) wide = double(float(console::NanOf(ctx.f{x}.f64, ctx.f{y}.f64, ctx.f{y}.f64)));',
                fpr(d, 'wide')]
    if mnemonic == 'fsqrt':
        return nan_checked(d, f'__asm__("vsqrtsd %1, %0, %0" : "=x"(r) : "m"(ctx.f{b}.f64));', ', '.join([f'ctx.f{b}.f64'] * 3))
    if mnemonic in ('fmadds', 'fmsubs', 'fnmadds', 'fnmsubs'):
        return hand_fused_single(d, a, b, c, 'msub' in mnemonic, mnemonic[1] == 'n')
    if mnemonic in ('fmadd', 'fmsub'):
        op = 'vfmadd132sd' if mnemonic == 'fmadd' else 'vfmsub132sd'
        return nan_checked(d, f'r = ctx.f{a}.f64; __asm__("{op} %1, %2, %0" : "+x"(r) : "m"(ctx.f{c}.f64), "x"(ctx.f{b}.f64));',
                           f'ctx.f{a}.f64, ctx.f{b}.f64, ctx.f{c}.f64')
    if mnemonic == 'stfs':
        offset = word & 0xFFFF
        return hand_stfs(d, f'ctx.r{a}.u32 + {offset - 0x10000 if offset & 0x8000 else offset}')
    if mnemonic == 'sync':  # a locked no-op on the stack: orders ordinary memory as mfence does
        return ['__asm__ volatile("lock orl $0, (%%rsp)" : : : "memory", "cc");']
    if mnemonic == 'stfsx':
        return hand_stfs(d, f'ctx.r{a}.u32 + ctx.r{b}.u32' if a else f'ctx.r{b}.u32')
    if mnemonic == 'sraw':
        return ['uint64_t s, n, lost; uint8_t negative, some;',
                f'__asm__("movslq %[rs], %[s]\\n\\tmovl %[rb], %k[n]\\n\\tandl $63, %k[n]\\n\\tbzhiq %[n], %[s], %[lost]\\n\\t'
                'setne %[some]\\n\\ttestq %[s], %[s]\\n\\tsets %[negative]\\n\\tsarxq %[n], %[s], %[s]" '
                ': [s] "=&r"(s), [n] "=&r"(n), [lost] "=&r"(lost), [some] "=&q"(some), [negative] "=&q"(negative) '
                f': [rs] "m"(ctx.r{d}.u32), [rb] "m"(ctx.r{b}.u32) : "cc");',
                f'ctx.xer.ca = some & negative; ctx.r{a}.u64 = s;']
    candidate = vector.INTEGER_CANDIDATES.get(mnemonic)
    if candidate:
        a, b = (f'_mm_load_si128((__m128i*)ctx.v{n}.u8)' for n in (a, b))
        return [f'_mm_store_si128((__m128i*)ctx.v{d}.u8, {candidate.format(a=a, b=b)});']
    return None


def unused_words(named):
    """[(mnemonic, word)]: the vector integer instructions on registers all different, for the test against the
    manual's reference: those no title has, and those a title only has on repeated registers."""
    layouts = [(m, 4 << 26 | xo | (6 << 6 if m in vector.VMX_VA.values() else 0)) for t in (vector.VMX_VX, vector.VMX_VA) for xo, m in t.items()]
    layouts += [(m, op << 26 | value) for op, _, value, m in vector.VMX128_FORMS if op in (5, 6)]
    out = []
    for m, word in layouts:
        base = m.rstrip('.')
        base = base[:-3] if base.endswith('128') else base
        if base in vector.INTEGER or base in vector.INTEGER_CANDIDATES:
            out.append((m, word | 3 << 21 | 4 << 16 | 5 << 11))
    # The integer instructions the manuals have and the titles do not: the OE forms, rldcl / rldcr, mfxer, mcrxr and what
    # the reference recompiler has no form of.
    registers = 3 << 21 | 4 << 16 | 5 << 11
    for m, xo in (('add', 266), ('addc', 10), ('adde', 138), ('addme', 234), ('addze', 202), ('subf', 40), ('subfc', 8),
                  ('subfe', 136), ('subfme', 232), ('subfze', 200), ('neg', 104), ('mullw', 235), ('mulld', 233),
                  ('divw', 491), ('divwu', 459), ('divd', 489), ('divdu', 457)):
        fields = registers & (~(31 << 11) if m in ('addme', 'addze', 'subfme', 'subfze', 'neg') else -1)
        out += [(m + o + dot, 31 << 26 | fields | xo << 1 | (o == 'o') << 10 | (dot == '.'))
                for o in ('', 'o') for dot in ('', '.')]
    out += [(m, word | registers) for m, word in (
        ('and', 0x7C000038), ('andc', 0x7C000078), ('or', 0x7C000378), ('orc', 0x7C000338), ('xor', 0x7C000278), ('nor', 0x7C0000F8),
        ('nand', 0x7C0003B8), ('eqv', 0x7C000238), ('slw', 0x7C000030), ('srw', 0x7C000430), ('sraw', 0x7C000630), ('sld', 0x7C000036),
        ('srd', 0x7C000436), ('srad', 0x7C000634), ('srawi', 0x7C000670), ('sradi', 0x7C000674), ('mulhw', 0x7C000096),
        ('mulhwu', 0x7C000016), ('mulhd', 0x7C000092), ('mulhdu', 0x7C000012), ('rlwnm', 0x5C0001BE), ('rlwimi', 0x500001BE),
        ('rlwinm', 0x540001BE), ('rldic', 0x780001C8), ('rldicl', 0x780001C0), ('rldicr', 0x780001C4), ('rldimi', 0x780001CC),
        ('rldcl', 0x780001D0), ('rldcr', 0x780001D2))]
    out += [(m, word) for m, word in (
        ('extsb', 0x7C830774), ('extsh', 0x7C830734), ('extsw', 0x7C8307B4), ('cntlzw', 0x7C830034), ('cntlzd', 0x7C830074),
        ('mfxer', 0x7C6102A6), ('mtxer', 0x7C6103A6), ('mcrxr', 0x7F000400), ('mfcr', 0x7C600026), ('mtcrf', 0x7C638120),
        ('mcrf', 0x4F080000), ('crand', 0x4C221A02), ('crandc', 0x4C221902), ('creqv', 0x4C221A42), ('crnand', 0x4C2219C2),
        ('crnor', 0x4C221842), ('cror', 0x4C221B82), ('crorc', 0x4C221B42), ('crxor', 0x4C221982), ('mulli', 0x1C64FFF9),
        ('subfic', 0x20648001), ('addic', 0x30648001), ('addic.', 0x34648001), ('cmpw', 0x7C032000), ('cmpd', 0x7F232000),
        ('cmplw', 0x7F032040), ('cmpld', 0x7F232040))]
    return out


# The reference recompiler's statements for the words status_words times that it has a builder for.
REFERENCE_FPSCR = {'mffs': ['ctx.f1.u64 = ctx.fpscr.loadFromHost();'],
                   'mtfsf': ['ctx.fpscr.storeFromGuest(ctx.f1.u32);']}


def status_words():
    """[(mnemonic, word, base registers)]: the multiple and string forms (r29 on, 12 bytes at r4, or r4 + r6), and the
    FPSCR and VSCR forms, the
    stream hints, isync and the VMX128 forms that had no row. The bench gives lswx and stswx a byte count of 12."""
    at, indexed = [(4, SCRATCH)], [(4, SCRATCH), (6, 0x40)]
    middle = [(4, SCRATCH), (6, 0x48)]
    return [('lmw', 0xBBA40000, at), ('stmw', 0xBFA40000, at), ('lswi', 0x7FA464AA, at), ('stswi', 0x7FA465AA, at),
            ('lswx', 0x7E84342A, indexed), ('stswx', 0x7E84352A, indexed), ('mtfsb0', 0xFFC0008C, []),
            ('mtfsb1', 0xFFE0004C, []), ('mtfsfi', 0xFF80210C, []), ('mcrfs', 0xFC9C0080, []),
            ('mffs', 0xFC20048E, []), ('mtfsf', 0xFDFE0D8E, []),
            ('mfvscr', 0x10600604, []), ('mtvscr', 0x10001E44, []),
            ('dst', 0x7C2432AC, []), ('dstt', 0x7E4432AC, []), ('dstst', 0x7C2432EC, []), ('dststt', 0x7E4432EC, []),
            ('dss', 0x7C20066C, []), ('dssall', 0x7E00066C, []), ('isync', 0x4C00012C, []),
            ('lvlxl128', 0x10C4360B, middle), ('lvrxl128', 0x10A4364F, middle), ('stvrxl128', 0x1344374B, middle),
            ('stvxl128', 0x13E433CF, indexed), ('lvsl128', 0x10C4300B, middle), ('lvsr128', 0x1084304F, middle),
            ('lvlxl', 0x7C84360E, middle), ('lvrxl', 0x7CA4364E, middle), ('stvlxl', 0x7D24370E, middle),
            ('stvrxl', 0x7C64374E, middle), ('dcbfl', 0x7C2430AC, middle), ('icbi', 0x7C0437AC, middle)]


def ours(word):
    """Any360's statements, None for a word the translator does not take or leaves to the runtime."""
    try:
        return Instruction(0x82000000, word).code
    except Unsupported:
        return None


# Instructions no title has, with the reference recompiler's statements for one word (its builders).
def load_update(d, load):
    return ['ea = ctx.r10.u32 + ctx.r11.u32;', f'ctx.r{d}.s64 = {load}(ea));', 'ctx.r10.u32 = ea;']


def byte_swapped_block(v):
    return [f'simde_mm_store_si128((simde__m128i*)ctx.{v}.u8, simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)'
            'REX_RAW_ADDR(ea)), simde_mm_load_si128((simde__m128i*)VectorMaskL)));']


def condition_field(field, register):
    low = 28 - 4 * field
    return [f'ctx.cr{field}.{name} = (ctx.r{register}.u32 & 0x{1 << (low + 3 - i):X}) != 0;'
            for i, name in enumerate(('lt', 'gt', 'eq', 'so'))]


UNUSED_STATEMENTS = {
    'lhaux': ('7D2A5AEE', load_update(9, 'int16_t(REX_LOAD_U16')),
    'lwaux': ('7D2A5AEA', load_update(9, 'int32_t(REX_LOAD_U32')),
    'stfdux': ('7C2A5DEE', ['ea = ctx.r10.u32 + ctx.r11.u32;', 'REX_STORE_U64(ea, ctx.f1.u64);', 'ctx.r10.u32 = ea;']),
    'lvebx': ('7D20500E', ['ea = (ctx.r10.u32) & ~0xF;'] + byte_swapped_block('v9')),
    'stvebx': ('7D20510E', ['ea = ctx.r10.u32;', 'REX_STORE_U8(ea, ctx.v9.u8[15 - (ea & 0xF)]);']),
    'vrfip': ('1120528A', ['simde_mm_store_ps(ctx.v9.f32, simde_mm_round_ps(simde_mm_load_ps(ctx.v10.f32), '
                           'SIMDE_MM_FROUND_TO_POS_INF | SIMDE_MM_FROUND_NO_EXC));']),
    'fcmpo': ('FF011040', ['ctx.cr6.compare(ctx.f1.f64, ctx.f2.f64);']),
    'mtocrf': ('7D380120', condition_field(0, 9)),
}


def rows():
    """[(mnemonic, word, base registers, {form: statements})] of the instructions the harness runs."""
    out = []
    table = json.loads((TESTS / 'rexglue_statements.json').read_text(encoding='utf-8'))
    table.update({m: {'word': w, 'statements': s} for m, (w, s) in UNUSED_STATEMENTS.items() if m not in table})
    for mnemonic, row in table.items():
        word = int(row['word'], 16)
        forms = {'rexglue': row['statements'], 'any360': ours(word), 'hand': hand(mnemonic, word)}
        text = '\n'.join(row['statements'] + (forms['any360'] or []))
        if forms['any360'] is None or HOOKS.search(text):
            continue
        bases = []
        if MEMORY.search(text):
            a, b = (word >> 16) & 31, (word >> 11) & 31
            indexed = word >> 26 in (4, 31)
            if a:
                bases.append((a, SCRATCH))
            if indexed:
                bases.append((b, 0x40 if a else SCRATCH))
                # The partial vector forms move nothing right (or all of it left) at an aligned address: take the middle.
                if mnemonic.startswith(('lvlx', 'lvrx', 'stvlx', 'stvrx')):
                    bases[-1] = (b, bases[-1][1] + 8)
        out.append((mnemonic, word, bases, forms))
    named = {row[0] for row in out}
    for mnemonic, word in unused_words(named):
        out.append((mnemonic, word, [], {'rexglue': None, 'any360': ours(word), 'hand': hand(mnemonic, word)}))
    for mnemonic, word, bases in status_words():
        out.append((mnemonic, word, bases, {'rexglue': REFERENCE_FPSCR.get(mnemonic), 'any360': ours(word), 'hand': None}))
    return out


def identifier(mnemonic, word):
    return f'{mnemonic}_{word:08X}'.replace('.', '_rc').replace('+', '_plus').replace('-', '_minus')


UNIT = '''// Generated by tools/instruction_bench.py: each instruction as form "{form}".
#include <atomic>
#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

#include <immintrin.h>

#include <rex/ppc/context.h>
#include <rex/ppc/intrinsics.h>

#define ANY360_CPU_CONTEXT PPCContext
#include "any360/xdk/ppc_console.h"
#include "any360/xdk/ppc_console_vmx.h"
#include "any360/xdk/ppc_reservation.h"
#include "any360/xdk/ppc_status.h"
#include "any360/xdk/ppc_vector_integer.h"
#include "any360/xdk/ppc_model.h"
#include "cpu_instruction_tables.h"
#include "cpu_instruction_support.h"

namespace any360::cpu::instructions {{
namespace {{
'''


def unit(form, table):
    out = [UNIT.format(form=form)]
    entries = []
    for mnemonic, word, _, forms in table:
        code = forms[form]
        name = identifier(mnemonic, word)
        if code is None:
            entries.append(f'    {{"{mnemonic}", nullptr, {{nullptr, nullptr}}}},')
            continue
        out.append(f'__attribute__((always_inline)) inline void {name}_body(PPCContext& __restrict ctx, ANY360_BASE base) {{')
        out.append('  [[maybe_unused]] uint32_t ea{}; [[maybe_unused]] PPCRegister temp{}; [[maybe_unused]] PPCVRegister vTemp{};')
        out += ['  ' + line for line in code] + ['}']
        out.append(f'void {name}_one(PPCContext& __restrict ctx, uint8_t* memory) {{ {name}_body(ctx, ANY360_MEMORY(memory)); }}')
        for n in REPEATS:
            out.append(f'void {name}_{n}(PPCContext& __restrict ctx, uint8_t* memory) {{ '
                       f'ANY360_REPEAT_{n}({name}_body(ctx, ANY360_MEMORY(memory)); ANY360_BARRIER;) }}')
        entries.append(f'    {{"{mnemonic}", &{name}_one, {{&{name}_64, &{name}_128}}}},')
    out += ['}  // namespace', f'extern const Form k{form.capitalize()}[] = {{', *entries, '};',
            '}  // namespace any360::cpu::instructions', '']
    return '\n'.join(out)


def tables(table):
    differences = json.loads((TESTS / 'isa_differences.json').read_text(encoding='utf-8'))
    declared = {}
    for row in differences['expected']:
        for mnemonic in row['ids']:
            declared.setdefault(mnemonic, []).append(f'ref::{row["condition"]}')
    lines = ['// Generated by tools/instruction_bench.py from rexglue_statements.json and isa_differences.json.', '#pragma once', '',
             '#include <cstdint>', '', '#include <rex/ppc/context.h>', '', '#include "float_reference.h"', '',
             'namespace any360::cpu::instructions {', '',
             'using Run = void (*)(PPCContext& __restrict, uint8_t*);',
             'struct Form {', '  const char* name;', '  Run one;', '  Run blocks[2];', '};',
             'struct Row {', '  const char* name;', '  uint32_t word;', '  bool memory;',
             '  struct { uint8_t number; uint32_t value; } bases[2];',
             '  uint32_t expected;  // the conditions under which ReXGlue\'s result is known not to be the console\'s', '};',
             f'inline constexpr int kRows = {len(table)};', f'inline constexpr uint32_t kScratch = 0x{SCRATCH:X};',
             'inline constexpr Row kTable[] = {']
    for mnemonic, word, bases, _ in table:
        padded = (bases + [(0, 0), (0, 0)])[:2]
        lines.append(f'    {{"{mnemonic}", 0x{word:08X}u, {"true" if bases else "false"}, '
                     f'{{{", ".join(f"{{{n}, 0x{v:X}u}}" for n, v in padded)}}}, '
                     f'{" | ".join(sorted(set(declared.get(mnemonic, declared.get(mnemonic.rstrip("."), ["0"])))))}}},')
    lines += ['};', 'extern const Form kRexglue[], kAny360[], kHand[];', '', '}  // namespace any360::cpu::instructions', '']
    return '\n'.join(lines)


SYMBOL = re.compile(r'^[0-9a-f]+ <(.+)>:$')
MACHINE = re.compile(r'^\s+[0-9a-f]+:\s+([a-z][a-z0-9]*)')


def count(objdump, objects):
    """{form: {name: machine instructions of one}}: the blocks of 128 less those of 64, up to the function's return, so
    without the code out of line after it."""
    out = {}
    for path in objects:
        text = subprocess.run([str(objdump), '-d', '--no-show-raw-insn', '-C', str(path)],
                              check=True, capture_output=True, text=True).stdout
        counts, name, returned = {}, None, False
        for line in text.splitlines():
            m = SYMBOL.match(line)
            if m:
                name, returned = m.group(1).split('(')[0].split('::')[-1], False
                counts[name] = 0
                continue
            m = MACHINE.match(line)
            if m and name and not returned:
                returned = m.group(1).startswith('ret')
                counts[name] += not returned
        form = re.search(r'cpu_instruction_([a-z0-9]+)\.cpp', Path(path).name).group(1)
        out[form] = {n[:-4]: (counts[n] - counts[f'{n[:-4]}_64']) / 64 for n in counts
                     if n.endswith('_128') and f'{n[:-4]}_64' in counts}
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--out', type=Path)
    parser.add_argument('--count', type=Path, metavar='OBJDUMP')
    parser.add_argument('objects', nargs='*')
    args = parser.parse_args()
    if args.count:
        counts = count(args.count, args.objects)
        print('mnemonic ' + ' '.join(counts))
        for mnemonic, word, _, _ in rows():
            name = identifier(mnemonic, word)
            print(mnemonic, *(f'{c[name]:.2f}' if name in c else '-' for c in counts.values()))
        return
    if not args.out:
        parser.error('--out is required')
    args.out.mkdir(parents=True, exist_ok=True)
    table = rows()
    (args.out / 'cpu_instruction_tables.h').write_text(tables(table), encoding='utf-8')
    for form in FORMS:
        (args.out / f'cpu_instruction_{form}.cpp').write_text(unit(form, table), encoding='utf-8')
    print(f'instruction_bench: {len(table)} instructions, {sum(1 for r in table if r[3]["hand"])} with a hand form')


if __name__ == '__main__':
    main()
