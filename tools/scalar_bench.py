#!/usr/bin/env python3
"""The blocks of layer/cpu/tests/cpu_scalar_bench.cpp: for each timed floating-point instruction, its PowerPC words
in a dependency chain of N and of 2N instructions and over eight independent registers (N and 2N), and one instruction
alone (the fused operations' bit-exactness test, cpu_scalar_fma_tests). Writes, in <folder>:
- scalar_bench_cases.txt, the blocks as a cases file of tools/ppc_translate.py, and its translation twice, with
  ReXGlue's results (--rexglue-rules; the console's: tools/instruction_bench.py), so that the check of the statements
  below shows that switch gives ReXGlue's own (Any360's
  code, cpu_scalar_translated.h, and the same in another namespace for the build with the host's FMA unit,
  cpu_scalar_translated_fma.h);
- cpu_scalar_reference.h, the same blocks as ReXGlue's recompiler writes them (REFERENCE: each statement as it stands
  in a title's generated code); the tool stops if the translation's statements differ;
- cpu_scalar_floor.h, each block's operations on host registers (locals), the host's floor;
- cpu_scalar_table_<unit>.cpp, a table of the blocks for each compilation unit with its own flags, and
  cpu_scalar_tables.h, their declarations.

  python -I tools/scalar_bench.py --out <folder> [--count <N>]
  python -I tools/scalar_bench.py --histogram <title's generated folder>...   (the mnemonics' counts, Markdown)
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# name: (primary opcode, extended opcode, form). Form 'ab': frD = frA op frB; 'ac': frD = frA op frC; 'acb': frD =
# frA * frC op frB (fsel: frA >= 0 ? frC : frB); 'b': frD = op frB; 'cmp': crfD = frA compared with frB.
INSTRUCTIONS = {
    'fadd': (63, 21, 'ab'), 'fsub': (63, 20, 'ab'), 'fmul': (63, 25, 'ac'), 'fmadd': (63, 29, 'acb'),
    'fmsub': (63, 28, 'acb'), 'fnmsub': (63, 30, 'acb'), 'fnmadd': (63, 31, 'acb'),
    'fadds': (59, 21, 'ab'), 'fsubs': (59, 20, 'ab'), 'fmuls': (59, 25, 'ac'), 'fmadds': (59, 29, 'acb'),
    'fmsubs': (59, 28, 'acb'), 'fnmsubs': (59, 30, 'acb'), 'fnmadds': (59, 31, 'acb'),
    'fmr': (63, 72, 'b'), 'fneg': (63, 40, 'b'), 'fabs': (63, 264, 'b'), 'fcmpu': (63, 0, 'cmp'),
    'frsp': (63, 12, 'b'), 'fcfid': (63, 846, 'b'), 'fdivs': (59, 18, 'ab'), 'fsel': (63, 23, 'acb'),
    'fctiwz': (63, 15, 'b'), 'fctidz': (63, 815, 'b'), 'fctiw': (63, 14, 'b'), 'fctid': (63, 814, 'b'),
}

# ReXGlue's statement for each instruction, d/a/b/c the register numbers. Source: Crackdown's generated code
# (crackdown-xbox360-recompiled/generated/default/crackdown_recomp.*.cpp), the first occurrence of each mnemonic.
REFERENCE = {
    'fadd': 'ctx.f{d}.f64 = ctx.f{a}.f64 + ctx.f{b}.f64;',
    'fsub': 'ctx.f{d}.f64 = ctx.f{a}.f64 - ctx.f{b}.f64;',
    'fmul': 'ctx.f{d}.f64 = ctx.f{a}.f64 * ctx.f{c}.f64;',
    'fmadd': 'ctx.f{d}.f64 = std::fma(ctx.f{a}.f64, ctx.f{c}.f64, ctx.f{b}.f64);',
    'fmsub': 'ctx.f{d}.f64 = std::fma(ctx.f{a}.f64, ctx.f{c}.f64, -ctx.f{b}.f64);',
    'fnmsub': 'ctx.f{d}.f64 = -std::fma(ctx.f{a}.f64, ctx.f{c}.f64, -ctx.f{b}.f64);',
    'fnmadd': 'ctx.f{d}.f64 = -std::fma(ctx.f{a}.f64, ctx.f{c}.f64, ctx.f{b}.f64);',
    'fadds': 'ctx.f{d}.f64 = double(float(ctx.f{a}.f64 + ctx.f{b}.f64));',
    'fsubs': 'ctx.f{d}.f64 = double(float(ctx.f{a}.f64 - ctx.f{b}.f64));',
    'fmuls': 'ctx.f{d}.f64 = double(float(ctx.f{a}.f64 * ctx.f{c}.f64));',
    'fmadds': 'ctx.f{d}.f64 = double(float(std::fma(ctx.f{a}.f64, ctx.f{c}.f64, ctx.f{b}.f64)));',
    'fmsubs': 'ctx.f{d}.f64 = double(float(std::fma(ctx.f{a}.f64, ctx.f{c}.f64, -ctx.f{b}.f64)));',
    'fnmsubs': 'ctx.f{d}.f64 = double(float(-std::fma(ctx.f{a}.f64, ctx.f{c}.f64, -ctx.f{b}.f64)));',
    'fnmadds': 'ctx.f{d}.f64 = double(float(-std::fma(ctx.f{a}.f64, ctx.f{c}.f64, ctx.f{b}.f64)));',
    'fmr': 'ctx.f{d}.f64 = ctx.f{b}.f64;',
    'fneg': 'ctx.f{d}.u64 = ctx.f{b}.u64 ^ 0x8000000000000000;',
    'fabs': 'ctx.f{d}.u64 = ctx.f{b}.u64 & ~0x8000000000000000;',
    'fcmpu': 'ctx.cr{d}.compare(ctx.f{a}.f64, ctx.f{b}.f64);',
    'frsp': 'ctx.f{d}.f64 = double(float(ctx.f{b}.f64));',
    'fcfid': 'ctx.f{d}.f64 = double(ctx.f{b}.s64);',
    'fdivs': 'ctx.f{d}.f64 = double(float(ctx.f{a}.f64 / ctx.f{b}.f64));',
    'fsel': 'ctx.f{d}.f64 = ctx.f{a}.f64 >= 0.0 ? ctx.f{c}.f64 : ctx.f{b}.f64;',
    'fctiwz': 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x80000000U) : (ctx.f{b}.f64 >= double(INT_MAX)) ? '
              'INT_MAX : simde_mm_cvttsd_si32(simde_mm_load_sd(&ctx.f{b}.f64));',
    'fctidz': 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x8000000000000000ULL) : (ctx.f{b}.f64 > '
              'double(LLONG_MAX)) ? LLONG_MAX : simde_mm_cvttsd_si64(simde_mm_load_sd(&ctx.f{b}.f64));',
    'fctid': 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x8000000000000000ULL) : (ctx.f{b}.f64 > '
             'double(LLONG_MAX)) ? LLONG_MAX : simde_mm_cvtsd_si64(simde_mm_load_sd(&ctx.f{b}.f64));',
    # No title of the five has an fctiw: ReXGlue's fctiwz statement with the current rounding mode's conversion.
    'fctiw': 'ctx.f{d}.s64 = std::isnan(ctx.f{b}.f64) ? int64_t(0x80000000U) : (ctx.f{b}.f64 >= double(INT_MAX)) ? '
             'INT_MAX : simde_mm_cvtsd_si32(simde_mm_load_sd(&ctx.f{b}.f64));',
}
# Where Any360 follows the ISA and ReXGlue does not: fctid and fctidz saturate a value of 2^63 or more (and +infinity)
# to 0x7FFFFFFFFFFFFFFF; ReXGlue tests > 2^63, and 2^63 itself converts to 0x8000000000000000. Their blocks are
# translated without --rexglue-rules and compared with this statement, the reference keeps ReXGlue's.
DEVIATES = {name: REFERENCE[name].replace('> double(LLONG_MAX)', '>= double(LLONG_MAX)')
            for name in ('fctid', 'fctidz')}
# The spellings that differ between the two with the same meaning, normalized only for the comparison: ReXGlue writes
# the sign mask without a suffix (an unsigned long long either way) and the SSE intrinsics through SIMDe (simde_mm_*,
# the intrinsics themselves on x86).
SPELLINGS = [(r'(0x[0-9A-F]{16})ull\b', r'\1'), (r'\bsimde_mm_', '_mm_')]


# The instructions whose blocks the compiler would fold (a negation twice is none, a rounding to single twice is one,
# a compare's flags overwritten unread are dropped, a conversion's integer read back as a double runs into zero): in
# the timed blocks each result is kept by an empty asm (KEEP: no instruction, the value made opaque), in all three
# builds alike, after the statements are compared. A conversion reads the constant f9 in its independent blocks.
KEEP = {'fneg', 'fabs', 'frsp', 'fcmpu', 'fctiwz', 'fctidz', 'fctiw', 'fctid'}
KEEP_SOURCE = {'fctiwz', 'fctidz', 'fctiw', 'fctid'}


def kept(statement, source=False):
    """The statement and the asm that keeps the register it writes: a double in a vector register, an integer view in a
    general register, a compare's field in memory (as in PPCContext). With source, the register it reads is made
    opaque first (a conversion of an unchanged register would be computed once)."""
    target = re.match(r'(\s*)((?:ctx\.)?(f|cr)\d+)\.(\w+)', statement)
    indent, register, view = target.group(1), target.group(2), target.group(4)
    lines = [statement]
    if source:
        read = re.search(r'isnan\(((?:ctx\.)?f\d+)\.f64\)', statement).group(1)
        lines.insert(0, f'{indent}ANY360_SCALAR_KEEP({read}.f64);')
    if target.group(3) == 'cr':
        return lines + [f'{indent}ANY360_SCALAR_KEEP_CR({register});']
    if view == 'f64':
        return lines + [f'{indent}ANY360_SCALAR_KEEP({register}.f64);']
    return lines + [f'{indent}ANY360_SCALAR_KEEP_INT({register}.{view});']


def keep_translated(path):
    """The translated header with the KEEP instructions' results kept, as in the reference and the floor."""
    out, name = [], None
    for line in path.read_text(encoding='utf-8').splitlines():
        m = re.match(r'^(?:static )?inline void (\w+?)_(?:one|chain_\d+|indep_\d+)\(.*\{$', line)
        if m:
            name = m.group(1)
        elif line == '}':
            name = None
        statement = name in KEEP and re.match(r'\s*ctx\.(f|cr)\d+\.', line)
        out += kept(line, name in KEEP_SOURCE) if statement else [line]
    path.write_text('\n'.join(out) + '\n', encoding='utf-8')


def with_functions(text, other, names):
    """text with the functions of names as other has them: the blocks of DEVIATES, translated without ReXGlue's rules."""
    def functions(source):
        return {m.group(1): m.group(0) for m in re.finditer(r'^inline void (\w+)\(.*\{\n(?:.*\n)*?\}$', source, re.M)
                if m.group(1) in names}
    mine, theirs = functions(text), functions(other)
    if set(mine) != names or set(theirs) != names:
        raise SystemExit(f'scalar_bench: blocks not found: {", ".join(sorted(names - (set(mine) & set(theirs))))}')
    for name in names:
        text = text.replace(mine[name], theirs[name])
    return text


def spelled(statement):
    for pattern, replacement in SPELLINGS:
        statement = re.sub(pattern, replacement, statement)
    return statement
# Before the first floating-point instruction of a block, whose mode is not known there (the same source: before an
# fadd as before an fadds or frsp).
FLUSH = 'ctx.fpscr.disableFlushMode();'
BLR = 0x4E800020


def word(name, d, a, b, c):
    op, xo, form = INSTRUCTIONS[name]
    if form == 'cmp':
        d <<= 2
    return (op << 26) | (d << 21) | (a << 16) | (b << 11) | (c << 6) | (xo << 1)


def block(name, count, chain):
    """The (d, a, b, c) of each instruction: a chain on f1 (f2, f3 the other operands); else f1-f8 in turn, each its
    own chain, f9 and f10 the other operands. A compare has no chain: cr6 from f1 and f2, else cr0-cr7 in turn from
    f1-f8 and f9."""
    form = INSTRUCTIONS[name][2]
    regs = []
    for i in range(count):
        d = 1 if chain else 1 + i % 8
        b, c = (2, 3) if chain else (9, 10)
        if form == 'cmp':
            regs.append((6, 1, 2, 0) if chain else (i % 8, d, 9, 0))
        elif form == 'b':
            regs.append((d, 0, 9 if name in KEEP_SOURCE and not chain else d, 0))
        elif form == 'ab':
            regs.append((d, d, b, 0))
        elif form == 'ac':
            regs.append((d, d, 0, b))
        else:
            regs.append((d, d, c, b))
    return regs


def blocks(count):
    """For each instruction: <name>_one (one instruction, the fused operations' bit-exactness test), then the chain
    and the independent blocks of count and of 2 * count instructions."""
    for name in INSTRUCTIONS:
        yield f'{name}_one', name, block(name, 1, True)
        for chain in (True, False):
            for n in (count, 2 * count):
                yield f'{name}_{"chain" if chain else "indep"}_{n}', name, block(name, n, chain)


def bodies(header):
    """{function name: [statements]} of a translated header."""
    found = {}
    function = r'^(?:static )?inline void (\w+)\(Ctx& ctx, const Memory& base\) \{\n(.*?)^\}'
    for m in re.finditer(function, header, re.M | re.S):
        found[m.group(1)] = [s.strip() for s in m.group(2).splitlines() if s.strip() and s.strip() != 'return;']
    return found


def histogram(folders):
    """The scalar floating-point mnemonics' static counts in titles' generated code (one `// mnemonic` comment an
    instruction), per title and in all, most written first."""
    mnemonic = re.compile(r'^\s*// (f[a-z]+|mffs|mtfsf[a-z]*|mtfsb[01])\.? (?:f[0-9]|cr[0-7]|[0-9])', re.M)
    totals, per = {}, []
    for folder in folders:
        counts = {}
        for path in sorted(Path(folder).glob('*.cpp')):
            for m in mnemonic.finditer(path.read_text(encoding='utf-8', errors='replace')):
                counts[m.group(1)] = counts.get(m.group(1), 0) + 1
        per.append((Path(folder), counts))
        for k, v in counts.items():
            totals[k] = totals.get(k, 0) + v
    names = [p.parent.parent.name if p.name == 'default' else p.name for p, _ in per]
    print('| mnemonic | all | ' + ' | '.join(names) + ' |')
    print('|---|---:|' + '---:|' * len(names))
    for k in sorted(totals, key=lambda k: -totals[k]):
        print(f'| {k} | {totals[k]} | ' + ' | '.join(str(c.get(k, 0)) for _, c in per) + ' |')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', type=Path)
    parser.add_argument('--count', type=int, default=64)
    parser.add_argument('--histogram', type=Path, nargs='+', help="titles' generated folders: print the counts")
    args = parser.parse_args()
    if args.histogram:
        histogram(args.histogram)
        return
    if not args.out:
        parser.error('--out is required')
    args.out.mkdir(parents=True, exist_ok=True)
    cases = args.out / 'scalar_bench_cases.txt'
    all_blocks = list(blocks(args.count))
    lines = [fn + ' ' + ' '.join(f'{word(name, *r):08X}' for r in regs) + f' {BLR:08X}'
             for fn, name, regs in all_blocks]
    cases.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    for header, namespace in (('cpu_scalar_translated.h', 'scalar'), ('cpu_scalar_translated_fma.h', 'scalar_fma')):
        path, isa = args.out / header, args.out / f'isa_{header}'
        for out, rules in ((path, ['--rexglue-rules']), (isa, [])):
            subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_translate.py'), '--cases', str(cases),
                            '--bench-cases', *rules, '--namespace', f'any360::cpu::translated::{namespace}',
                            '--out', str(out)], check=True, stdout=subprocess.DEVNULL)
        text = with_functions(path.read_text(encoding='utf-8'), isa.read_text(encoding='utf-8'),
                              {fn for fn, name, _ in all_blocks if name in DEVIATES})
        isa.unlink()
        path.write_text(text.replace('\ninline void ', '\nstatic inline void '), encoding='utf-8')
    ours = bodies((args.out / 'cpu_scalar_translated.h').read_text(encoding='utf-8'))
    head = '// Generated by tools/scalar_bench.py from scalar_bench_cases.txt.'
    reference = [head + ' ReXGlue\'s statements for each block.', '#pragma once', '', '#include <climits>',
                 '#include <cmath>', '',
                 '#include <rex/ppc/context.h>', '', 'namespace any360::cpu::reference::scalar {', '']
    floor = [head + ' Each block\'s operations on host registers (locals).', '#pragma once', '', '#include <climits>',
             '#include <cmath>', '#include <cstdint>', '', '#include <emmintrin.h>', '', '#include <rex/ppc/context.h>',
             '', '// The namespace is the including unit\'s.', 'namespace ANY360_FLOOR_NAMESPACE {', '',
             'union FloorFpr {', '  double f64;', '  uint64_t u64;', '  int64_t s64;', '};',
             'using Cr = decltype(PPCContext::cr0);', '']
    differ = []
    for fn, name, regs in all_blocks:
        statements = [REFERENCE[name].format(d=d, a=a, b=b, c=c) for d, a, b, c in regs]
        expected = [DEVIATES.get(name, REFERENCE[name]).format(d=d, a=a, b=b, c=c) for d, a, b, c in regs]
        if [spelled(s) for s in ours.get(fn, [])] != [spelled(s) for s in [FLUSH] + expected]:
            differ.append(fn)
        reference.append(f'static inline void {fn}(PPCContext& ctx, uint8_t* base) {{')
        timed = [k for s in statements for k in (kept(s, name in KEEP_SOURCE) if name in KEEP else [s])]
        reference += ['  ' + s for s in [FLUSH] + timed] + ['}', '']
        ours_timed = [k for s in expected for k in (kept(s, name in KEEP_SOURCE) if name in KEEP else [s])]
        crs = sorted({d for d, _, _, _ in regs}) if INSTRUCTIONS[name][2] == 'cmp' else []
        floor.append(f'static inline void {fn}(double* f, uint32_t* cr) {{')
        floor.append('  FloorFpr ' + ', '.join(f'f{i}{{f[{i}]}}' for i in range(1, 11)) + ';')
        if crs:
            floor.append('  Cr ' + ', '.join(f'cr{k}{{}}' for k in crs) + ';')
        floor += ['  ' + re.sub(r'ctx\.(f|cr)(\d+)', r'\1\2', s) for s in ours_timed]
        floor += ['  ' + ' '.join(f'f[{i}] = f{i}.f64;' for i in range(1, 9))]
        floor += ['  ' + ' '.join(f'cr[{k}] = cr{k}.raw();' for k in crs)] if crs else []
        floor += ['}', '']
    for header in ('cpu_scalar_translated.h', 'cpu_scalar_translated_fma.h'):
        keep_translated(args.out / header)
    reference.append('}  // namespace any360::cpu::reference::scalar')
    floor.append('}  // namespace ANY360_FLOOR_NAMESPACE')
    (args.out / 'cpu_scalar_reference.h').write_text('\n'.join(reference) + '\n', encoding='utf-8')
    (args.out / 'cpu_scalar_floor.h').write_text('\n'.join(floor) + '\n', encoding='utf-8')
    # One table of function pointers a compilation unit, each built with its own flags (layer/cpu/CMakeLists.txt): the
    # blocks, in the order of scalar_bench_cases.txt.
    tables = {
        'reference': ('cpu_scalar_reference.h', 'any360::cpu::reference::scalar', 'ContextBlock', 'kReference',
                      '[](PPCContext& c, uint8_t* b) {{ ns::{fn}(c, b); }}'),
        'translated': ('cpu_scalar_translated.h', 'any360::cpu::translated::scalar', 'ContextBlock', 'kTranslated',
                       '[](PPCContext& c, uint8_t* b) {{ ns::{fn}(c, any360::xdk::Memory{{b}}); }}'),
        'translated_fma': ('cpu_scalar_translated_fma.h', 'any360::cpu::translated::scalar_fma', 'ContextBlock',
                           'kTranslatedFma',
                           '[](PPCContext& c, uint8_t* b) {{ ns::{fn}(c, any360::xdk::Memory{{b}}); }}'),
        'floor': ('cpu_scalar_floor.h', 'any360::cpu::floor::scalar', 'FloorBlock', 'kFloor', '&ns::{fn}'),
        'floor_fma': ('cpu_scalar_floor.h', 'any360::cpu::floor::scalar_fma', 'FloorBlock', 'kFloorFma', '&ns::{fn}'),
    }
    # The FMA units build only the blocks for the host's FMA unit (target("fma"), internal linkage): every header the
    # blocks include comes first, built for the baseline, so no inline function of one name exists in two builds.
    for unit, (header, namespace, kind, table, entry) in tables.items():
        included = [line for line in (args.out / header).read_text(encoding='utf-8').splitlines()
                    if line.startswith('#include')]
        blocks_include = [f'#include "{header}"']
        if unit.endswith('_fma'):
            push = '#pragma clang attribute push(__attribute__((target("fma"))), apply_to = function)'
            blocks_include = included + [push, *blocks_include, '#pragma clang attribute pop']
        body = [head, '#include <rex/ppc/context.h>', '', '#include "any360/xdk/ppc_model.h"',
                '#define ANY360_CPU_CONTEXT PPCContext', f'#define ANY360_FLOOR_NAMESPACE {namespace}',
                '#include "cpu_scalar_tables.h"', *blocks_include, '',
                'namespace any360::cpu::scalar_bench {', 'namespace {', f'namespace ns = {namespace};', '}',
                f'extern const {kind} {table}[] = {{']
        body += [f'    {{"{fn}", {entry.format(fn=fn)}}},' for fn, _, _ in all_blocks]
        body += ['};', '}  // namespace any360::cpu::scalar_bench', '']
        (args.out / f'cpu_scalar_table_{unit}.cpp').write_text('\n'.join(body), encoding='utf-8')
    (args.out / 'cpu_scalar_tables.h').write_text('\n'.join([
        head + ' The tables of cpu_scalar_table_*.cpp.', '#pragma once', '', '#include <cstdint>', '',
        '#include <rex/ppc/context.h>', '', 'namespace any360::cpu::scalar_bench {', '',
        'struct ContextBlock {', '  const char* name;', '  void (*run)(PPCContext&, uint8_t*);', '};',
        'struct FloorBlock {', '  const char* name;', '  void (*run)(double*, uint32_t*);', '};',
        f'inline constexpr int kBlocks = {len(all_blocks)};', f'inline constexpr int kCount = {args.count};',
        '// The instructions whose timed results are kept (tools/scalar_bench.py, KEEP).',
        '#define ANY360_SCALAR_KEEP(x) __asm__ volatile("" : "+x"(x))',
        '#define ANY360_SCALAR_KEEP_INT(x) __asm__ volatile("" : "+r"(x))',
        '#define ANY360_SCALAR_KEEP_CR(x) __asm__ volatile("" : "+m"(x))',
        'inline constexpr const char* kKept[] = {' + ', '.join(f'"{k}"' for k in sorted(KEEP)) + '};',
        '// The instructions where the translation follows the ISA and ReXGlue\'s statement does not (DEVIATES).',
        'inline constexpr const char* kDeviates[] = {' + ', '.join(f'"{k}"' for k in sorted(DEVIATES)) + '};',
        'extern const ContextBlock kReference[], kTranslated[], kTranslatedFma[];',
        'extern const FloorBlock kFloor[], kFloorFma[];', '', '}  // namespace any360::cpu::scalar_bench', '']),
        encoding='utf-8')
    if differ:
        sys.exit(f'scalar_bench: the translation differs from ReXGlue\'s statements in {", ".join(differ)}')
    print(f'scalar_bench: {len(ours)} blocks, the translation\'s statements equal to ReXGlue\'s in every one (but '
          f'{", ".join(sorted(DEVIATES))}: the ISA\'s)')


if __name__ == '__main__':
    main()
