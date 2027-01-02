#!/usr/bin/env python3
"""Any360's PowerPC translator: a title's functions, read from the PowerPC words of its XEX image, as C++.

Each function becomes `inline void sub_<address>(Ctx& ctx, const Memory& base)` on any360/xdk/ppc_model.h's context and
guest memory: one statement block per instruction, a label where a branch lands, the callees taken along. The
instructions covered (docs/CPU.md lists them with their encodings) are the most used ones of the known titles
(docs/ROADMAP.md); a function with any other instruction, a branch out of the function to anywhere but another
function's start, or a call to a function that cannot be translated, is left out. A
branch to another function's start is a tail call (the callee, then a return). A call or branch to one of the ABI's
register save and restore helpers (found by their code: GPRs and lr, FPRs, vector registers) becomes the helper of
ppc_model.h. Vector instructions (VMX and VMX128) work on v0-v127 as the recompiled code keeps them, each guest vector's
bytes reversed in the host register; the flush mode (denormals kept for the scalar unit, flushed for the vector unit)
is set where an instruction needs the other one than the mode known at that point. `bctrl` becomes
`ANY360_CPU_CALL_INDIRECT(ctx, base, target)`, which the code that includes the header defines: the title's function
table in a title, a recorded handler in the tests. The same for what needs the runtime: a call or branch to an import's
thunk (with --xex, which names the libraries) becomes `ANY360_CPU_CALL_IMPORT(ctx, base, <library>, <ordinal>)`, `mtmsrd`
takes or releases the global lock (`ANY360_CPU_ENTER_GLOBAL_LOCK()`, `ANY360_CPU_LEAVE_GLOBAL_LOCK()`) and `mfmsr`
reads the context's EE (under `--rexglue-rules` the lock, `ANY360_CPU_CHECK_GLOBAL_LOCK()`), `mftb` reads `ANY360_CPU_QUERY_TIMEBASE()`, and a trap whose condition holds calls
`ANY360_CPU_TRAP(ctx, base, <type>)`. `bctr` through a jump table (found from the words before it: the table's `lis` /
`addi`, its `lwzx`, `lhzx` or `lbzx`, the `add` of a base and the bound check `cmplwi` or `clrlwi` of the index) becomes
a `switch` on the index register with a label for each entry; any other `bctr`, and `bnectr`, a tail call through
ANY360_CPU_CALL_INDIRECT; `blrl` a call through it to lr. A call to the C runtime's setjmp or longjmp (found by their
code) becomes the host's, keyed by the guest buffer's address: `ANY360_CPU_SETJMP(buffer)` (the context saved before it,
put back when it returns from a longjmp, r3 its value) and `ANY360_CPU_LONGJMP(ctx, base, buffer, value)`. A section
of `mfmsr` / `mtmsrd` that holds only a reservation runs without the global lock (its `mfmsr`
under `--rexglue-rules` reads `ANY360_CPU_GLOBAL_LOCK_STATE()`).

  python -I tools/ppc_translate.py --image <default_image.bin> --functions <functions-<title>.json> \\
      [--xex <default.xex>] --namespace <ns> --out <header> (--root <address>... | --pick <count> [--min <instructions>]
      [--leaves])
  python -I tools/ppc_translate.py --cases <cases.txt> --namespace <ns> --out <header>

A cases file has one function a line: `<name> <hex word> <hex word> ...` (the words of a function that ends in blr), for
the instruction tests, each at 0x10000; a line `import <hex address> <library> <ordinal>` makes that address an import's
thunk for the cases, a line `setjmp <hex address>` or `longjmp <hex address>` that address the C runtime's function;
a line `@<hex address> <hex word> ...` puts data words there (a jump table), which the translator
reads and the header lists in kCaseData for the tests to write into guest memory.
"""
import argparse
import json
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from ppc import common, flow  # noqa: E402
from ppc.common import BCTR, IMAGE_BASE, Unsupported  # noqa: E402,F401
from ppc import status_string  # noqa: E402
from ppc.flow import (decode_at, decode_function, discover, find_jump, function_body, import_libraries,  # noqa: E402,F401
                      import_thunk, jump_table, translate_tree)

# The mnemonics (as the recompiled code's comments name them, without a branch hint or a record dot) whose encodings
# Instruction.decode translates. Each one is in a case of the instruction tests (--cases checks it).
COVERED_MNEMONICS = (
    'li', 'addi', 'lis', 'addis', 'lwz', 'stw', 'stwu', 'ld', 'std', 'lfs', 'stfs', 'fmuls',
    'cmpw', 'cmplw', 'cmpd', 'cmpld', 'cmpwi', 'cmplwi', 'cmpdi', 'cmpldi', 'rlwinm', 'clrlwi', 'rotlwi',
    'or', 'mr', 'add', 'mflr', 'mtlr', 'mfctr', 'mtctr', 'b', 'bl', 'blr',
    'blt', 'bgt', 'beq', 'bso', 'bge', 'ble', 'bne', 'bns', 'beqlr', 'bnelr', 'bltlr', 'bgelr', 'bgtlr', 'blelr',
    'bsolr', 'bnslr',
    'bdnz', 'bdz', 'bdnzf', 'bdnzt', 'bdzf', 'bdzlr', 'bdnzlr', 'fcmpo', 'mtocrf', 'stvebx',
    'lbz', 'lhz', 'stb', 'sth', 'lwzx', 'lbzx', 'lhzx', 'stwx', 'stbx', 'sthx', 'lfd', 'stfd', 'lfsx', 'stfsx',
    'subf', 'ori', 'oris', 'xori', 'andi', 'nop', 'and', 'andc', 'xor', 'nor', 'not', 'neg', 'extsb', 'extsh',
    'extsw', 'cntlzw', 'slw', 'srw', 'srawi', 'rlwimi', 'mulli', 'mullw', 'addic', 'subfic',
    'fmr', 'fneg', 'fabs', 'frsp', 'fcmpu', 'fadds', 'fsubs', 'fdivs', 'fmadds', 'fmsubs', 'fnmsubs',
    'fadd', 'fsub', 'fmul', 'fdiv', 'fmadd', 'fmsub', 'bctrl',
    'rldicl', 'clrldi', 'rotldi', 'rldicr', 'rldimi', 'addze',
    'dcbt', 'dcbf', 'sync', 'lwsync', 'eieio',
    'mfmsr', 'mtmsrd', 'mftb', 'mftbu', 'tw', 'twi', 'td', 'tdi', 'twllei', 'twlgei', 'tdllei', 'tdlgei',
    'bctr', 'bnectr', 'blrl',
    'lbzu', 'lhzu', 'lhau', 'lwzu', 'ldu', 'stbu', 'sthu', 'stdu', 'lbzux', 'lhzux', 'lhaux', 'lwzux', 'lwaux', 'ldux',
    'stbux', 'sthux', 'stwux', 'stdux', 'lfsu', 'lfdu', 'stfsu', 'stfdu', 'lfsux', 'lfdux', 'stfsux', 'stfdux',
    'lha', 'lhax', 'lwa', 'lwax', 'ldx', 'stdx', 'lfdx', 'stfdx', 'stfiwx', 'lwbrx', 'lhbrx', 'stwbrx', 'sthbrx',
    'lwarx', 'ldarx', 'stwcx', 'stdcx', 'dcbz', 'dcbzl', 'dcbtst', 'dcbst', 'db16cyc', 'cctpl', 'cctpm',
    'andis', 'xoris', 'orc', 'eqv', 'nand', 'sld', 'srd', 'sraw', 'srad', 'sradi', 'cntlzd', 'rlwnm', 'rotlw', 'rldic',
    'addc', 'adde', 'addme', 'subfc', 'subfe', 'subfme', 'subfze', 'mulhw', 'mulhwu', 'mulhd', 'mulhdu', 'mulld',
    'divw', 'divwu', 'divd', 'divdu', 'mcrf', 'crand', 'crandc', 'creqv', 'crnand', 'crnor', 'cror', 'crorc', 'crxor',
    'mfcr', 'mfocrf', 'mtcrf', 'mtcr', 'mtxer',
    'fcfid', 'fctiw', 'fctiwz', 'fctid', 'fctidz', 'fsqrt', 'fsqrts', 'fsel', 'fres', 'frsqrte', 'fnmadd', 'fnmadds',
    'fnmsub', 'fnabs',
    'lvx', 'lvx128', 'stvx', 'stvx128', 'lvlx', 'lvlx128', 'lvrx', 'lvrx128', 'stvewx', 'stvewx128', 'stvlx',
    'stvlx128', 'vaddfp', 'vaddfp128', 'vsubfp', 'vsubfp128', 'vmulfp128', 'vmaddfp', 'vmaddfp128', 'vmaddcfp128',
    'vnmsubfp', 'vnmsubfp128', 'vmsum3fp128', 'vmsum4fp128', 'vcfsx', 'vcsxwfp128', 'vor', 'vor128', 'vxor',
    'vxor128', 'vand', 'vand128', 'vandc', 'vandc128', 'vnor', 'vnor128', 'vsel', 'vsel128', 'vmrghw', 'vmrghw128',
    'vmrglw', 'vmrglw128', 'vspltw', 'vspltw128', 'vspltisw', 'vspltisw128', 'vpermwi128', 'vrlimi128', 'vsldoi',
    'vsldoi128', 'vperm', 'vperm128', 'mffs', 'mtfsf',
    'vsldoi128', 'vperm', 'vperm128',
    'lvsl', 'lvsl128', 'lvsr', 'lvsr128', 'stvrx', 'stvrx128', 'vspltisb', 'vspltish', 'vrefp', 'vrefp128',
    'vrsqrtefp', 'vrsqrtefp128', 'vmaxfp', 'vmaxfp128', 'vminfp', 'vminfp128', 'vslw', 'vslw128', 'vsrw', 'vsrw128',
    'vsraw', 'vsraw128', 'vcfux', 'vcuxwfp128', 'vctsxs', 'vcfpsxws128', 'vupkd3d128',
    'vcmpeqfp', 'vcmpeqfp128', 'vcmpgefp', 'vcmpgefp128', 'vcmpgtfp', 'vcmpgtfp128', 'vcmpbfp', 'vcmpbfp128',
    'vcmpequw', 'vcmpequw128', 'vslb', 'vctuxs', 'vcfpuxws128', 'vpkd3d128',
    'vaddubm', 'vadduhm', 'vadduwm', 'vaddubs', 'vadduws', 'vsubuhm', 'vmaxsw', 'vavgsb', 'vavgsh', 'vcmpgtuh',
    'vmrghb', 'vmrghh', 'vmrglb', 'vmrglh', 'vspltb', 'vsplth', 'vupkhsb', 'vupkhsb128', 'vupkhsh', 'vupklsb',
    'vupklsb128', 'vupklsh', 'vsr', 'vrfin', 'vrfin128', 'vrfiz', 'vrfiz128', 'vrfip', 'vrfip128', 'vrfim', 'vrfim128',
    'vexptefp', 'vexptefp128', 'vlogefp', 'vlogefp128', 'vpkswss', 'vpkswss128', 'vpkuhus', 'vpkuhus128', 'vpkuwus', 'vpkuwus128', 'stvehx',
    'vaddsws', 'vsubshs', 'lvehx',
    'lmw', 'stmw', 'lswi', 'lswx', 'stswi', 'stswx', 'mtfsb0', 'mtfsb1', 'mtfsfi', 'mcrfs', 'mfvscr', 'mtvscr',
    'dss', 'dssall', 'dst', 'dstt', 'dstst', 'dststt', 'isync', 'lvlxl128', 'lvrxl128', 'stvrxl128', 'stvxl128',
    'ba', 'bc', 'bca', 'bcctr', 'bcctrl', 'bcl', 'bcla', 'bclr', 'bclrl', 'bdnza', 'bdnzfa', 'bdnzfl', 'bdnzfla',
    'bdnzflr', 'bdnzflrl', 'bdnzl', 'bdnzla', 'bdnzlrl', 'bdnzta', 'bdnztl', 'bdnztla', 'bdnztlr', 'bdnztlrl', 'bdza',
    'bdzfa', 'bdzfl', 'bdzfla', 'bdzflr', 'bdzflrl', 'bdzl', 'bdzla', 'bdzlrl', 'bdzt', 'bdzta', 'bdztl', 'bdztla',
    'bdztlr', 'bdztlrl', 'beqa', 'beqctr', 'beqctrl', 'beql', 'beqla', 'beqlrl', 'bgea', 'bgectr', 'bgectrl', 'bgel',
    'bgela', 'bgelrl', 'bgta', 'bgtctr', 'bgtctrl', 'bgtl', 'bgtla', 'bgtlrl', 'bla', 'blea', 'blectr', 'blectrl',
    'blel', 'blela', 'blelrl', 'blta', 'bltctr', 'bltctrl', 'bltl', 'bltla', 'bltlrl', 'bnea', 'bnectrl', 'bnel',
    'bnela', 'bnelrl', 'bnsa', 'bnsctr', 'bnsctrl', 'bnsl', 'bnsla', 'bnslrl', 'bsoa', 'bsoctr', 'bsoctrl', 'bsol',
    'bsola', 'bsolrl', 'mfvrsave', 'mtvrsave',
    'dcbfl', 'icbi', 'lvlxl', 'lvrxl', 'stvlxl', 'stvrxl')
COVERED = re.compile(r'(%s)[+-]?\.?' % '|'.join(COVERED_MNEMONICS))

HEADER = '''// Generated by tools/ppc_translate.py from {source}: {what}.
// Do not edit by hand; run the tool again.
#pragma once

#include <atomic>
#include <bit>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

#include <emmintrin.h>

#include "any360/xdk/ppc_console.h"
#include "any360/xdk/ppc_console_vmx.h"
#include "any360/xdk/ppc_reservation.h"
#include "any360/xdk/ppc_status.h"
#include "any360/xdk/ppc_vector_integer.h"
#include "any360/xdk/ppc_model.h"

#ifndef ANY360_CPU_CONTEXT
#define ANY360_CPU_CONTEXT ::any360::xdk::ppc_model::Ctx
#endif
#ifdef ANY360_CPU_VOLATILE_MEMORY
#define ANY360_CPU_MEMORY_ACCESS volatile_memory::
#else
#define ANY360_CPU_MEMORY_ACCESS
#endif

namespace {namespace} {{

namespace console = any360::xdk::ppc_console;
namespace integer = any360::xdk::ppc_vector;
namespace guest_reservation = any360::xdk::ppc_reservation;
using any360::xdk::Memory;
using Ctx = ANY360_CPU_CONTEXT;
using Reg = std::remove_cvref_t<decltype(std::declval<Ctx&>().r0)>;
using VReg = std::remove_cvref_t<decltype(std::declval<Ctx&>().v0)>;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Load8;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Load16;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Load32;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Load64;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Store8;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Store16;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Store32;
using any360::xdk::ppc_model::ANY360_CPU_MEMORY_ACCESS Store64;
using any360::xdk::ppc_model::PermEpi8;
using any360::xdk::ppc_model::PermutePs;
using any360::xdk::ppc_model::Raw;
using any360::xdk::ppc_model::RestFpr;
using any360::xdk::ppc_model::RestGprLr;
using any360::xdk::ppc_model::RestVmx;
using any360::xdk::ppc_model::SaveFpr;
using any360::xdk::ppc_model::SaveGprLr;
using any360::xdk::ppc_model::SaveVmx;
using any360::xdk::ppc_model::ShuffleEpi8;
using any360::xdk::ppc_model::VectorMaskL;
using any360::xdk::ppc_model::VectorMaskR;
using any360::xdk::ppc_model::Vmaddfp;
using any360::xdk::ppc_model::Vmsum3fp;
using any360::xdk::ppc_model::Vmsum4fp;
using any360::xdk::ppc_model::Vnmsubfp;
using any360::xdk::ppc_model::kPack2101010_Min2;
using any360::xdk::ppc_model::kPack2101010_Min10;
using any360::xdk::ppc_model::kPack2101010_Max2;
using any360::xdk::ppc_model::kPack2101010_Max10;
using any360::xdk::ppc_model::Vctuxs;
using any360::xdk::ppc_model::Vsr;
using any360::xdk::ppc_model::AddsEpu32;
using any360::xdk::ppc_model::AvgEpi8;
using any360::xdk::ppc_model::AvgEpi16;
using any360::xdk::ppc_model::CmpgtEpu16;
using any360::xdk::ppc_model::Vexptefp;
using any360::xdk::ppc_model::Vlogefp;
using any360::xdk::ppc_model::SllvEpi8;
using any360::xdk::ppc_model::VectorShiftTableR;
using any360::xdk::ppc_model::VectorShiftTableL;
using any360::xdk::ppc_model::Vrsqrtefp;
using any360::xdk::ppc_model::Vctsxs;
using any360::xdk::ppc_model::SllvEpi32;
using any360::xdk::ppc_model::CvtEpu32Ps;

'''


def header(source, what, namespace, bodies):
    out = [HEADER.format(source=source, what=what, namespace=namespace)]
    names = [name for name, _ in bodies]
    out += [f'inline void {n}(Ctx& ctx, const Memory& base);' for n in names]
    out.append('')
    for _, body in bodies:
        out += body + ['']
    out.append(f'}}  // namespace {namespace}')
    return '\n'.join(out) + '\n'


def add_whole_title_arguments(parser):
    parser.add_argument('--whole-title', action='store_true',
                        help="--image and the --module pairs are all of the title's code: mtxer keeps XER's byte count "
                             'only if some of it has lswx, stswx or mfxer')
    parser.add_argument('--module', action='append', default=[], type=Path, metavar='IMAGE',
                        help="another code module of the title, for --whole-title")


def choose_byte_count(args, image):
    """Sets common.KEEP_BYTE_COUNT for a title: always kept unless the whole title was given and none of it reads it."""
    common.KEEP_BYTE_COUNT = True
    if not args.whole_title:
        return
    images = [image] + [other.read_bytes() for other in args.module]
    common.KEEP_BYTE_COUNT = status_string.title_reads_byte_count(images)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--image', type=Path)
    parser.add_argument('--xex', type=Path, help="the title's XEX: its import libraries name the calls to imports")
    parser.add_argument('--functions', type=Path)
    parser.add_argument('--cases', type=Path)
    parser.add_argument('--namespace', required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--root', action='append', default=[])
    parser.add_argument('--pick', type=int, default=0)
    parser.add_argument('--min', type=int, default=8)
    parser.add_argument('--leaves', action='store_true')
    parser.add_argument('--keep-global-lock', action='store_true',
                        help='every mfmsr / mtmsrd section keeps the global lock (the benchmark of reservation sections)')
    parser.add_argument('--rexglue-rules', action='store_true',
                        help="ReXGlue's results where they are not the console's (the comparisons with its code)")
    parser.add_argument('--list', type=Path, help='writes the picked roots, one hex address a line')
    add_whole_title_arguments(parser)
    parser.add_argument('--bench-cases', action='store_true',
                        help='a cases file of benchmark blocks: no check that every covered instruction has a case')
    args = parser.parse_args()
    flow.KEEP_GLOBAL_LOCK = args.keep_global_lock
    common.REFERENCE_RULES = args.rexglue_rules

    if args.cases:
        text = args.cases.read_text(encoding='utf-8')
        tested = {item.split()[0].rstrip('.+-') for line in text.splitlines() if line.startswith('# ')
                  for item in line[2:].split(';') if item.strip()}
        untested = [m for m in COVERED_MNEMONICS if m not in tested]
        if untested and not args.bench_cases:
            raise SystemExit(f'ppc_translate: covered but in no case of {args.cases.name}: {", ".join(untested)}')
        lines = [line.split('#', 1)[0].strip() for line in text.splitlines()]
        if args.whole_title:  # the cases are the title
            common.KEEP_BYTE_COUNT = any(status_string.reads_byte_count(int(h, 16)) for line in lines
                                         if line and not line.startswith('@')
                                         and line.split()[0] not in ('import', 'setjmp', 'longjmp')
                                         for h in line.split()[1:])
        data = [(int(line[1:].split()[0], 16), [int(h, 16) for h in line.split()[1:]]) for line in lines
                if line.startswith('@')]
        imports = {int(line.split()[1], 16): (line.split()[2], int(line.split()[3])) for line in lines
                   if line.split()[:1] == ['import']}
        jumps = {int(line.split()[1], 16): line.split()[0] for line in lines
                 if line.split()[:1] in (['setjmp'], ['longjmp'])}
        bodies = []
        for line in lines:
            if not line or line.startswith('@') or line.split()[0] in ('import', 'setjmp', 'longjmp'):
                continue
            name, *hex_words = line.split()
            words = [int(h, 16) for h in hex_words]
            memory = bytearray(struct.pack(f'>{len(words)}I', *words))
            for address, values in data:
                start = address - 0x10000
                memory.extend(bytes(max(0, start + 4 * len(values) - len(memory))))
                memory[start:start + 4 * len(values)] = struct.pack(f'>{len(values)}I', *values)
            instructions = decode_function(bytes(memory), 0x10000, len(words), 0x10000)
            if any(i.call and i.target != 0x10000 and i.target not in imports and i.target not in jumps
                   for i in instructions):
                raise SystemExit(f'ppc_translate: case {name} calls another address than its own start, an import, '
                                 'setjmp or longjmp')
            body = function_body(name, instructions, imports=imports, jumps=jumps)
            bodies.append((name, [line.replace('sub_00010000(', f'{name}(') for line in body]))
        if any(len(values) > 16 for _, values in data):
            raise SystemExit(f'ppc_translate: a data line of {args.cases.name} has more than 16 words')
        rows = ''.join(f'    {{0x{address:X}u, {len(values)}u, {{{", ".join(f"0x{v:08X}u" for v in values)}}}}},\n'
                       for address, values in data)
        case_data = ('struct CaseData {\n  uint32_t address, count;\n  uint32_t words[16];\n};\n'
                     f'inline constexpr CaseData kCaseData[] = {{\n{rows}}};\n\n')
        text = header(args.cases.name, 'the instruction test cases', args.namespace, bodies)
        text = text.replace(f'}}  // namespace {args.namespace}', case_data + f'}}  // namespace {args.namespace}')
        args.out.write_text(text, encoding='utf-8')
        print(f'ppc_translate: {len(bodies)} cases')
        return

    image = args.image.read_bytes()
    table = json.loads(args.functions.read_text(encoding='utf-8'))
    sizes = {int(r[0], 16): int(r[1]) for r in table['rows']}
    choose_byte_count(args, image)
    libraries = import_libraries(args.xex) if args.xex else ()
    done, order = set(), []
    roots = [int(r, 16) for r in args.root]
    if args.pick:
        picked = []
        for address in sorted(sizes):
            if sizes[address] < args.min:
                continue
            try:
                translate_tree(image, sizes, address, done, order, args.leaves, libraries)
                picked.append(address)
            except Unsupported:
                continue
            if len(picked) == args.pick:
                break
        roots = picked
    else:
        for root in roots:
            translate_tree(image, sizes, root, done, order, args.leaves, libraries)
    bodies = [(f'sub_{a:08X}', body) for a, body in order]
    what = f'{len(roots)} roots, {len(bodies)} functions'
    args.out.write_text(header(f'{args.image.name} ({table.get("name", "")})', what, args.namespace, bodies),
                        encoding='utf-8')
    if args.list:
        args.list.write_text(''.join(f'{r:08X}\n' for r in roots), encoding='utf-8')
    print(f'ppc_translate: {what}')


if __name__ == '__main__':
    main()
