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
thunk (with --xex, which names the libraries) becomes `ANY360_CPU_CALL_IMPORT(ctx, base, <library>, <ordinal>)`, `mfmsr`
/ `mtmsrd` read and take or release the global lock (`ANY360_CPU_CHECK_GLOBAL_LOCK()`, `ANY360_CPU_ENTER_GLOBAL_LOCK()`,
`ANY360_CPU_LEAVE_GLOBAL_LOCK()`), `mftb` reads `ANY360_CPU_QUERY_TIMEBASE()`, and a trap whose condition holds calls
`ANY360_CPU_TRAP(ctx, base, <type>)`. `bctr` through a jump table (found from the words before it: the table's `lis` /
`addi`, its `lwzx`, `lhzx` or `lbzx`, the `add` of a base and the bound check `cmplwi` or `clrlwi` of the index) becomes
a `switch` on the index register with a label for each entry; any other `bctr`, and `bnectr`, a tail call through
ANY360_CPU_CALL_INDIRECT; `blrl` a call through it to lr. A call to the C runtime's setjmp or longjmp (found by their
code) becomes the host's, keyed by the guest buffer's address: `ANY360_CPU_SETJMP(buffer)` (the context saved before it,
put back when it returns from a longjmp, r3 its value) and `ANY360_CPU_LONGJMP(ctx, base, buffer, value)`. A section
of `mfmsr` / `mtmsrd` that holds only a reservation runs without the global lock (`ANY360_CPU_GLOBAL_LOCK_STATE()`).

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
import bisect
import json
import re
import struct
from pathlib import Path

IMAGE_BASE = 0x82000000
BCTR = 0x4E800420

# The mnemonics (as the recompiled code's comments name them, without a branch hint or a record dot) whose encodings
# Instruction.decode translates. Each one is in a case of the instruction tests (--cases checks it).
COVERED_MNEMONICS = (
    'li', 'addi', 'lis', 'addis', 'lwz', 'stw', 'stwu', 'ld', 'std', 'lfs', 'stfs', 'fmuls',
    'cmpw', 'cmplw', 'cmpd', 'cmpld', 'cmpwi', 'cmplwi', 'cmpdi', 'cmpldi', 'rlwinm', 'clrlwi', 'rotlwi',
    'or', 'mr', 'add', 'mflr', 'mtlr', 'mfctr', 'mtctr', 'b', 'bl', 'blr',
    'blt', 'bgt', 'beq', 'bso', 'bge', 'ble', 'bne', 'bns', 'beqlr', 'bnelr', 'bltlr', 'bgelr', 'bgtlr', 'blelr',
    'bdnz', 'bdz', 'bdnzf', 'bdnzt', 'bdzf', 'bdzlr',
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
    'vexptefp', 'vexptefp128', 'vlogefp', 'vlogefp128', 'vpkswss', 'vpkswss128', 'vpkuhus', 'vpkuhus128', 'vpkuwus', 'vpkuwus128', 'stvehx')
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


CR_BITS = ('lt', 'gt', 'eq', 'so')


def ea(ra, d):
    return f'{d}u' if ra == 0 else f'ctx.r{ra}.u32 + {d}u' if d >= 0 else f'ctx.r{ra}.u32 - {-d}u'


def cr0(reg):
    return f'ctx.cr0.compare<int32_t>(ctx.r{reg}.s32, 0, ctx.xer);'


def eax(ra, rb):
    return f'ctx.r{rb}.u32' if ra == 0 else f'ctx.r{ra}.u32 + ctx.r{rb}.u32'


LOADS = {34: 'Load8', 40: 'Load16'}
STORES = {38: ('Store8', 'u8'), 44: ('Store16', 'u16')}
X_LOADS = {23: 'Load32', 87: 'Load8', 279: 'Load16'}
X_STORES = {151: ('Store32', 'u32'), 215: ('Store8', 'u8'), 407: ('Store16', 'u16')}
X_LOGICAL = {28: '{s} & {b}', 60: '{s} & ~{b}', 316: '{s} ^ {b}', 124: '~({s} | {b})'}
EXTEND = {922: 's16', 954: 's8', 986: 's32'}
SINGLE = {18: '/', 20: '-', 21: '+'}
DOUBLE = {18: '/', 20: '-', 21: '+'}
UPDATE_LOADS = {33: ('Load32', None), 35: ('Load8', None), 41: ('Load16', None), 43: ('Load16', 'int16_t')}
UPDATE_STORES = {39: ('Store8', 'u8'), 45: ('Store16', 'u16')}
FLOAT_UPDATES = {49: 'ctx.f{f}.f64 = double(std::bit_cast<float>(Load32(base, {ea})));',
                 51: 'ctx.f{f}.u64 = Load64(base, {ea});',
                 53: 'Store32(base, {ea}, std::bit_cast<uint32_t>(float(ctx.f{f}.f64)));',
                 55: 'Store64(base, {ea}, ctx.f{f}.u64);'}
X_UPDATE_LOADS = {55: ('Load32', None), 119: ('Load8', None), 311: ('Load16', None), 53: ('Load64', None),
                  375: ('Load16', 'int16_t'), 373: ('Load32', 'int32_t')}
X_UPDATE_STORES = {183: ('Store32', 'u32'), 247: ('Store8', 'u8'), 439: ('Store16', 'u16'), 181: ('Store64', 'u64')}
X_REST_LOADS = {21: ('Load64', None), 343: ('Load16', 'int16_t'), 341: ('Load32', 'int32_t')}
X_FLOAT = {599: FLOAT_UPDATES[51], 727: FLOAT_UPDATES[55], 983: 'Store32(base, {ea}, ctx.f{f}.u32);'}
X_FLOAT_UPDATES = {567: FLOAT_UPDATES[49], 631: FLOAT_UPDATES[51], 695: FLOAT_UPDATES[53], 759: FLOAT_UPDATES[55]}
X_REST_LOGICAL = {412: '{s} | ~{b}', 284: '~({s} ^ {b})', 476: '~({s} & {b})'}
CR_LOGIC = {257: '{a} & {b}', 129: '{a} & !{b}', 289: '!({a} ^ {b})', 225: '!({a} & {b})', 33: '!({a} | {b})',
            449: '{a} | {b}', 417: '{a} | !{b}', 193: '{a} ^ {b}'}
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


def trap(to, a_signed, a_unsigned, b_signed, b_unsigned):
    """A trap's statements: ANY360_CPU_TRAP(ctx, base, 0) under the TO field's conditions (signed <, >, ==, unsigned
    <, >), none for TO 0, unconditional for TO 31."""
    if to == 0:
        return []
    if to == 31:
        return ['ANY360_CPU_TRAP(ctx, base, 0);']
    terms = [f'{a} {op} {b}' for bit, a, op, b in (
        (16, a_signed, '<', b_signed), (8, a_signed, '>', b_signed), (4, a_signed, '==', b_signed),
        (2, a_unsigned, '<', b_unsigned), (1, a_unsigned, '>', b_unsigned)) if to & bit]
    return [f'if ({" || ".join(terms)}) ANY360_CPU_TRAP(ctx, base, 0);']


VECTOR_X = {103: 'lvx', 231: 'stvx', 519: 'lvlx', 551: 'lvrx', 199: 'stvewx', 647: 'stvlx', 6: 'lvsl', 38: 'lvsr',
            679: 'stvrx', 167: 'stvehx'}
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
VMX_VA = {42: 'vsel', 43: 'vperm', 44: 'vsldoi', 46: 'vmaddfp', 47: 'vnmsubfp'}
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


class Instruction:
    def __init__(self, address, word):
        self.address, self.word = address, word
        self.target = None      # a branch's target inside or outside the function
        self.call = False       # bl
        self.indirect = False   # bctrl: a call through the count register
        self.ends = False       # blr, b, or a branch with no fall-through
        self.fpu = False        # a floating-point instruction that runs with the flush mode off
        self.table = None       # bctr through a jump table: its targets, entry by entry
        self.mmio = False       # a load or store through ANY360_CPU_MM_LOADn / ANY360_CPU_MM_STOREn (mark_mmio)
        self.vmx = False        # a vector floating-point instruction that runs with the flush mode on
        self.mnemonic = None    # a vector instruction's mnemonic and operands, as the disassembler prints them
        self.operands = ()
        self.code = self.decode()

    def decode(self):
        rest = self.scalar_rest()
        if rest is not None:
            return rest
        w, a = self.word, self.address
        op = w >> 26
        rd, ra, rb = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        imm = w & 0xFFFF
        rc = w & 1
        if op in (4, 5, 6) or (op == 31 and (w >> 1) & 0x3FF in VECTOR_X):
            return self.vector()
        if op == 14:
            return [f'ctx.r{rd}.s64 = {s16(imm)};' if ra == 0 else f'ctx.r{rd}.s64 = ctx.r{ra}.s64 + {s16(imm)};']
        if op == 15:
            shifted = s16(imm) << 16
            return [f'ctx.r{rd}.s64 = {shifted}ll;' if ra == 0 else f'ctx.r{rd}.s64 = ctx.r{ra}.s64 + {shifted}ll;']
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
        if op == 48:
            self.fpu = True
            return [f'ctx.f{rd}.f64 = double(std::bit_cast<float>(Load32(base, {ea(ra, s16(imm))})));']
        if op == 50:
            self.fpu = True
            return [f'ctx.f{rd}.u64 = Load64(base, {ea(ra, s16(imm))});']
        if op == 52:
            self.fpu = True
            return [f'Store32(base, {ea(ra, s16(imm))}, std::bit_cast<uint32_t>(float(ctx.f{rd}.f64)));']
        if op == 54:
            self.fpu = True
            return [f'Store64(base, {ea(ra, s16(imm))}, ctx.f{rd}.u64);']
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
        if op == 59 and not rc:
            xo, frc = (w >> 1) & 31, (w >> 6) & 31
            self.fpu = True
            if xo in SINGLE and frc == 0:
                return [f'ctx.f{rd}.f64 = double(float(ctx.f{ra}.f64 {SINGLE[xo]} ctx.f{rb}.f64));']
            if xo == 25 and rb == 0:
                return [f'ctx.f{rd}.f64 = double(float(ctx.f{ra}.f64 * ctx.f{frc}.f64));']
            if xo in (28, 29, 30):
                return [f'ctx.f{rd}.f64 = double(float({self.fused(xo, ra, frc, rb)}));']
            raise Unsupported(f'opcode 59 xo {xo}')
        if op == 63 and not rc:
            xo, frc = (w >> 1) & 0x3FF, (w >> 6) & 31
            self.fpu = True
            if xo == 0 and not (w >> 21) & 3:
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
                return [f'ctx.f{rd}.f64 = {self.fused(xo5, ra, frc, rb)};']
            raise Unsupported(f'opcode 63 xo {xo}')
        if op in (10, 11):
            crf, wide = (w >> 23) & 7, (w >> 21) & 1
            if op == 11:
                t, v, k = ('int64_t', f'ctx.r{ra}.s64', s16(imm)) if wide else ('int32_t', f'ctx.r{ra}.s32', s16(imm))
            else:
                t, v, k = ('uint64_t', f'ctx.r{ra}.u64', imm) if wide else ('uint32_t', f'ctx.r{ra}.u32', imm)
            return [f'ctx.cr{crf}.compare<{t}>({v}, {k}, ctx.xer);']
        if op == 21:
            sh, mb, me = rb, (w >> 6) & 31, (w >> 1) & 31
            m = mask64(mb + 32, me + 32)
            rot = (f'std::rotl(uint64_t(ctx.r{rd}.u32) | (uint64_t(ctx.r{rd}.u32) << 32), {sh})' if sh
                   else f'(uint64_t(ctx.r{rd}.u32) | (uint64_t(ctx.r{rd}.u32) << 32))')
            return [f'ctx.r{ra}.u64 = {rot} & 0x{m:X}ull;'] + ([cr0(ra)] if rc else [])
        if op == 3:
            to, k = rd, s16(imm)
            if to == 31 and ra == 0:
                return [f'ANY360_CPU_TRAP(ctx, base, {k & 0xFFFF});']
            return trap(to, f'ctx.r{ra}.s32', f'ctx.r{ra}.u32', f'{k}', f'{k & 0xFFFFFFFF}u')
        if op == 2:
            k = s16(imm)
            return trap(rd, f'ctx.r{ra}.s64', f'ctx.r{ra}.u64', f'{k}ll', f'{k & 0xFFFFFFFFFFFFFFFF}ull')
        if op == 31:
            xo = (w >> 1) & 0x3FF
            if xo in (4, 68):
                wide = 64 if xo == 68 else 32
                return trap(rd, f'ctx.r{ra}.s{wide}', f'ctx.r{ra}.u{wide}', f'ctx.r{rb}.s{wide}', f'ctx.r{rb}.u{wide}')
            if xo == 83 and not ra and not rb:
                return ['std::atomic_thread_fence(std::memory_order_seq_cst);',
                        f'ctx.r{rd}.u64 = ANY360_CPU_CHECK_GLOBAL_LOCK();']
            if xo == 178 and ra == 1 and not rb:
                return ['std::atomic_thread_fence(std::memory_order_seq_cst);',
                        f'ctx.msr = (ctx.r{rd}.u32 & 0x8020) | (ctx.msr & ~0x8020);',
                        'ANY360_CPU_ENTER_GLOBAL_LOCK();' if rd == 13 else 'ANY360_CPU_LEAVE_GLOBAL_LOCK();']
            if xo == 371:
                tbr = ra | (rb << 5)
                if tbr not in (268, 269):
                    raise Unsupported(f'mftb {tbr}')
                return [f'ctx.r{rd}.u64 = ANY360_CPU_QUERY_TIMEBASE(){" >> 32" if tbr == 269 else ""};']
            if xo in (0, 32):
                crf, wide = (w >> 23) & 7, (w >> 21) & 1
                kind = 's' if xo == 0 else 'u'
                t = {('s', 0): 'int32_t', ('s', 1): 'int64_t', ('u', 0): 'uint32_t', ('u', 1): 'uint64_t'}[(kind, wide)]
                field = f'{kind}{64 if wide else 32}'
                return [f'ctx.cr{crf}.compare<{t}>(ctx.r{ra}.{field}, ctx.r{rb}.{field}, ctx.xer);']
            if xo in X_LOADS:
                return [f'ctx.r{rd}.u64 = {X_LOADS[xo]}(base, {eax(ra, rb)});']
            if xo in X_STORES:
                name, field = X_STORES[xo]
                return [f'{name}(base, {eax(ra, rb)}, ctx.r{rd}.{field});']
            if xo == 535:
                self.fpu = True
                return [f'ctx.f{rd}.f64 = double(std::bit_cast<float>(Load32(base, {eax(ra, rb)})));']
            if xo == 663:
                self.fpu = True
                return [f'Store32(base, {eax(ra, rb)}, std::bit_cast<uint32_t>(float(ctx.f{rd}.f64)));']
            record = [cr0(ra)] if rc else []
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
            if xo in (86, 278, 598, 854) and not rc:
                return []
            arithmetic = [cr0(rd)] if rc else []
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
            if xo in (339, 467):
                spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5)
                name = {8: 'lr', 9: 'ctr'}.get(spr)
                if not name:
                    raise Unsupported(f'spr {spr}')
                register = 'ctx.lr' if name == 'lr' else 'ctx.ctr.u64'
                return [f'ctx.r{rd}.u64 = {register};' if xo == 339 else f'{register} = ctx.r{rd}.u64;']
            raise Unsupported(f'opcode 31 xo {xo}')
        if op == 18:
            target = (s26(w) if w & 2 else a + s26(w)) & 0xFFFFFFFF
            self.target = target
            if w & 1:
                self.call = True
                return [f'ctx.lr = 0x{a + 4:X};', f'sub_{target:08X}(ctx, base);']
            self.ends = True
            return [f'goto loc_{target:08X};']
        if op == 16:
            bo, bi = rd, ra
            if w & 3:
                raise Unsupported('bc with link or absolute')
            target = (a + s14(w)) & 0xFFFFFFFF
            self.target = target
            decrement, condition = self.condition(bo, bi)
            if condition is None:
                self.ends = True
                return [f'goto loc_{target:08X};']
            return decrement + [f'if ({condition}) goto loc_{target:08X};']
        if w == 0x4E800421:
            self.indirect = True
            return [f'ctx.lr = 0x{a + 4:X};', 'ANY360_CPU_CALL_INDIRECT(ctx, base, ctx.ctr.u32);']
        if w == BCTR:
            self.ends = True
            return ['ANY360_CPU_CALL_INDIRECT(ctx, base, ctx.ctr.u32);', 'return;']
        if op == 19 and (w >> 1) & 0x3FF == 528 and not w & 1 and rd & 0x4:
            _, condition = self.condition(rd, ra)
            if condition is None:
                raise Unsupported('bcctr with BO 20 other than bctr')
            return [f'if ({condition}) {{ ANY360_CPU_CALL_INDIRECT(ctx, base, ctx.ctr.u32); return; }}']
        if w == 0x4E800021:
            self.indirect = True
            return ['{ const uint32_t target = uint32_t(ctx.lr);', f'ctx.lr = 0x{a + 4:X};',
                    'ANY360_CPU_CALL_INDIRECT(ctx, base, target); }']
        if op == 19 and (w >> 1) & 0x3FF == 16 and not w & 1:
            decrement, condition = self.condition(rd, ra)
            if condition is None:
                self.ends = True
                return ['return;']
            return decrement + [f'if ({condition}) return;']
        raise Unsupported(f'opcode {op}')

    def set_table(self, index, targets):
        self.table = targets
        self.code = [f'switch (ctx.r{index}.u32) {{']
        self.code += [f'case {n}: goto loc_{target:08X};' if target else f'case {n}: __builtin_trap();'
                      for n, target in enumerate(targets)]
        self.code += ['default: __builtin_trap();', '}']

    def scalar_rest(self):
        """The update, algebraic, byte-reversed, reservation and cache-zero forms of the loads and stores, the carry,
        high-multiply and divide forms, the 64-bit and register shifts, the condition register moves and logic, the
        floating-point conversions, square roots, selects and estimates, and the rounding mode's moves (mffs, mtfsf);
        None for any other word."""
        w = self.word
        op = w >> 26
        rd, ra, rb = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        imm = w & 0xFFFF
        rc = w & 1
        if op in UPDATE_LOADS:
            load, cast = UPDATE_LOADS[op]
            return self.update(ra, rd, ea(ra, s16(imm)), self.load_statement(rd, load, cast, 'ea'), True)
        if op in UPDATE_STORES:
            name, field = UPDATE_STORES[op]
            return self.update(ra, rd, ea(ra, s16(imm)), f'{name}(base, ea, ctx.r{rd}.{field});', False)
        if op == 42:
            return [self.load_statement(rd, 'Load16', 'int16_t', ea(ra, s16(imm)))]
        if op == 58 and w & 3 == 1:
            return self.update(ra, rd, ea(ra, s14(imm)), self.load_statement(rd, 'Load64', None, 'ea'), True)
        if op == 58 and w & 3 == 2:
            return [self.load_statement(rd, 'Load32', 'int32_t', ea(ra, s14(imm)))]
        if op == 62 and w & 3 == 1:
            return self.update(ra, rd, ea(ra, s14(imm)), f'Store64(base, ea, ctx.r{rd}.u64);', False)
        if op in FLOAT_UPDATES:
            self.fpu = True
            return self.update(ra, rd, ea(ra, s16(imm)), FLOAT_UPDATES[op].format(f=rd, ea='ea'), False)
        if op == 29:
            return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 & {imm << 16};', cr0(ra)]
        if op == 27:
            return [f'ctx.r{ra}.u64 = ctx.r{rd}.u64 ^ {imm << 16};']
        if op == 23:
            m = mask64(((w >> 6) & 31) + 32, ((w >> 1) & 31) + 32)
            return [f'ctx.r{ra}.u64 = std::rotl(uint64_t(ctx.r{rd}.u32) | (uint64_t(ctx.r{rd}.u32) << 32), '
                    f'ctx.r{rb}.u8 & 0x1F) & 0x{m:X}ull;'] + ([cr0(ra)] if rc else [])
        if op == 30 and (w >> 2) & 7 == 2:
            sh = rb | (((w >> 1) & 1) << 5)
            field = (w >> 5) & 0x3F
            m = mask64(((field & 1) << 5) | (field >> 1), 63 - sh)
            rot = f'std::rotl(ctx.r{rd}.u64, {sh})' if sh else f'ctx.r{rd}.u64'
            return [f'ctx.r{ra}.u64 = {rot} & 0x{m:X}ull;'] + ([cr0(ra)] if rc else [])
        if op == 19 and (w >> 1) & 0x3FF == 0 and not w & 0x0063F801:
            return [f'ctx.cr{(w >> 23) & 7} = ctx.cr{(w >> 18) & 7};']
        if op == 19 and (w >> 1) & 0x3FF in CR_LOGIC and not rc:
            a, b = f'ctx.cr{ra >> 2}.{CR_BITS[ra & 3]}', f'ctx.cr{rb >> 2}.{CR_BITS[rb & 3]}'
            return [f'ctx.cr{rd >> 2}.{CR_BITS[rd & 3]} = {CR_LOGIC[(w >> 1) & 0x3FF].format(a=a, b=b)};']
        if op == 31:
            return self.scalar_rest_x(w, rd, ra, rb, rc)
        if op == 63 and (w >> 1) & 0x3FF == 583 and not rc and not w & 0x001FF800:
            return [f'ctx.f{rd}.u64 = ctx.fpscr.loadFromHost();']
        if op == 63 and (w >> 1) & 0x3FF == 711 and not rc and not w & 0x02010000:
            fields = (w >> 17) & 0xFF
            if fields == 0xFF:
                return [f'ctx.fpscr.storeFromGuest(ctx.f{rb}.u32);']
            mask = sum(0xF << (4 * j) for j in range(8) if fields & (1 << (7 - j)))
            return [f'ctx.fpscr.storeFromGuest((ctx.fpscr.loadFromHost() & 0x{~mask & 0xFFFFFFFF:08X}u) | '
                    f'(ctx.f{rb}.u32 & 0x{mask:08X}u));']
        if op == 59 and not rc:
            return self.scalar_rest_float(rd, ra, rb, (w >> 6) & 31, (w >> 1) & 31, True)
        if op == 63 and not rc:
            return self.scalar_rest_float(rd, ra, rb, (w >> 6) & 31, (w >> 1) & 0x3FF, False)
        return None

    def scalar_rest_x(self, w, rd, ra, rb, rc):
        xo = (w >> 1) & 0x3FF
        record = [cr0(rd)] if rc else []
        record_a = [cr0(ra)] if rc else []
        if xo == 444 and rd == ra == rb and not rc:
            return []
        if (xo == 246 or (xo == 54 and rd == 0)) and not rc:
            return []
        if xo in X_UPDATE_LOADS and not rc:
            load, cast = X_UPDATE_LOADS[xo]
            return self.update(ra, rd, f'ctx.r{ra}.u32 + ctx.r{rb}.u32', self.load_statement(rd, load, cast, 'ea'), True)
        if xo in X_UPDATE_STORES and not rc:
            name, field = X_UPDATE_STORES[xo]
            return self.update(ra, rd, f'ctx.r{ra}.u32 + ctx.r{rb}.u32', f'{name}(base, ea, ctx.r{rd}.{field});', False)
        if xo in X_REST_LOADS and not rc:
            load, cast = X_REST_LOADS[xo]
            return [self.load_statement(rd, load, cast, eax(ra, rb))]
        if xo == 149 and not rc:
            return [f'Store64(base, {eax(ra, rb)}, ctx.r{rd}.u64);']
        if xo in X_FLOAT and not rc:
            self.fpu = True
            return [X_FLOAT[xo].format(f=rd, ea=eax(ra, rb))]
        if xo in X_FLOAT_UPDATES and not rc:
            self.fpu = True
            return self.update(ra, rd, f'ctx.r{ra}.u32 + ctx.r{rb}.u32', X_FLOAT_UPDATES[xo].format(f=rd, ea='ea'), False)
        if xo in (534, 790) and not rc:
            load = 'Load32' if xo == 534 else 'Load16'
            return [f'ctx.r{rd}.u64 = std::byteswap({load}(base, {eax(ra, rb)}));']
        if xo in (662, 918) and not rc:
            name, field = ('Store32', 'u32') if xo == 662 else ('Store16', 'u16')
            return [f'{name}(base, {eax(ra, rb)}, std::byteswap(ctx.r{rd}.{field}));']
        if xo in (20, 84):
            width = 32 if xo == 20 else 64
            return [f'ea = {eax(ra, rb)};', f'ctx.reserved.u{width} = *reinterpret_cast<uint{width}_t*>(Raw(base, ea));',
                    f'ctx.r{rd}.u64 = std::byteswap(ctx.reserved.u{width});']
        if xo in (150, 214) and rc:
            width = 32 if xo == 150 else 64
            return [f'ea = {eax(ra, rb)};', 'ctx.cr0.lt = 0;', 'ctx.cr0.gt = 0;',
                    f'ctx.cr0.eq = __sync_bool_compare_and_swap(reinterpret_cast<uint{width}_t*>(Raw(base, ea)), '
                    f'ctx.reserved.u{width}, std::byteswap(ctx.r{rd}.u{width}));', 'ctx.cr0.so = ctx.xer.so;']
        if xo == 1014 and rd in (0, 1) and not rc:
            size = 32 if rd == 0 else 128
            return [f'ea = ({eax(ra, rb)}) & ~{size - 1}u;', f'std::memset(Raw(base, ea), 0, {size});']
        if xo in X_REST_LOGICAL:
            value = X_REST_LOGICAL[xo].format(s=f'ctx.r{rd}.u64', b=f'ctx.r{rb}.u64')
            return [f'ctx.r{ra}.u64 = {value};'] + record_a
        if xo in (27, 539):
            shift = '<<' if xo == 27 else '>>'
            return [f'ctx.r{ra}.u64 = ctx.r{rb}.u8 & 0x40 ? 0 : (ctx.r{rd}.u64 {shift} (ctx.r{rb}.u8 & 0x3F));'] + record_a
        if xo == 792:
            return [f'{{ const uint32_t amount = ctx.r{rb}.u32 & 0x3F, n = amount > 31 ? 31 : amount;',
                    f'ctx.xer.ca = (ctx.r{rd}.s32 < 0) & ((ctx.r{rd}.u32 & ((1u << n) - 1)) != 0);',
                    f'ctx.r{ra}.s64 = ctx.r{rd}.s32 >> n; }}'] + record_a
        if xo == 794:
            return [f'{{ const uint64_t amount = ctx.r{rb}.u64 & 0x7F, n = amount > 63 ? 63 : amount;',
                    f'ctx.xer.ca = (ctx.r{rd}.s64 < 0) & ((ctx.r{rd}.u64 & ((1ull << n) - 1)) != 0);',
                    f'ctx.r{ra}.s64 = ctx.r{rd}.s64 >> n; }}'] + record_a
        if xo >> 1 == 413:
            sh = rb | ((xo & 1) << 5)
            if sh == 0:
                return ['ctx.xer.ca = 0;', f'ctx.r{ra}.s64 = ctx.r{rd}.s64;'] + record_a
            return [f'ctx.xer.ca = (ctx.r{rd}.s64 < 0) & ((ctx.r{rd}.u64 & 0x{(1 << sh) - 1:X}ull) != 0);',
                    f'ctx.r{ra}.s64 = ctx.r{rd}.s64 >> {sh};'] + record_a
        if xo == 58 and rb == 0:
            return [f'ctx.r{ra}.u64 = std::countl_zero(ctx.r{rd}.u64);'] + record_a
        if xo in CARRY and (rb == 0) >= (xo in (200, 232, 234)):
            return CARRY[xo](rd, ra, rb) + record
        if xo in WIDE_ARITHMETIC:
            return [WIDE_ARITHMETIC[xo].format(d=rd, a=ra, b=rb)] + record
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
        return None

    def scalar_rest_float(self, rd, ra, rb, frc, xo, single):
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
        self.fpu = True
        return [code]

    @staticmethod
    def load_statement(rd, load, cast, address):
        """rD from a load at address: zero-extended, or sign-extended through cast."""
        if cast:
            return f'ctx.r{rd}.s64 = {cast}({load}(base, {address}));'
        return f'ctx.r{rd}.u64 = {load}(base, {address});'

    @staticmethod
    def update(ra, rd, address, access, load):
        """An update form: the access at ea, then ea into rA's low word."""
        if ra == 0 or (load and ra == rd):
            raise Unsupported('update form with rA 0 or rA = rD')
        return [f'ea = {address};', access, f'ctx.r{ra}.u32 = ea;']

    def vector(self):
        """A VMX or VMX128 instruction (primary opcodes 4, 5, 6 and the vector loads and stores of 31), as the
        recompiled code has it: the guest vector's 16 bytes reversed in the host register (guest element i in host
        lane 3 - i), loads and stores shuffling with VectorMaskL."""
        w = self.word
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
            self.mnemonic, self.operands = name, (f'v{vd}', f'r{ra}', f'r{rb}')
            return self.vector_memory(name, vd, ra, rb)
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
        if base in ('vaddfp', 'vsubfp', 'vmulfp'):
            self.vmx = True
            code = store_ps(vd, f'_mm_{base[1:4]}_ps({ps(va)}, {ps(vb)})')
        elif name in ('vmaddfp', 'vnmsubfp'):
            self.vmx = True
            operands = (f'v{vd}', f'v{va}', f'v{vc}', f'v{vb}')
            code = store_ps(vd, f'{"Vmaddfp" if name == "vmaddfp" else "Vnmsubfp"}({ps(va)}, {ps(vc)}, {ps(vb)})')
        elif name in ('vmaddfp128', 'vnmsubfp128'):
            self.vmx = True
            operands = (f'v{vd}', f'v{va}', f'v{vb}', f'v{vd}')
            code = store_ps(vd, f'{"Vmaddfp" if base == "vmaddfp" else "Vnmsubfp"}({ps(va)}, {ps(vb)}, {ps(vd)})')
        elif name == 'vmaddcfp128':
            self.vmx = True
            operands = (f'v{vd}', f'v{va}', f'v{vd}', f'v{vb}')
            code = store_ps(vd, f'Vmaddfp({ps(va)}, {ps(vd)}, {ps(vb)})')
        elif base in ('vmsum3fp', 'vmsum4fp'):
            self.vmx = True
            code = store_ps(vd, f'{"Vmsum3fp" if base == "vmsum3fp" else "Vmsum4fp"}({ps(va)}, {ps(vb)})')
        elif name in ('vcfsx', 'vcsxwfp128'):
            self.vmx = True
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
            self.vmx = True
            operands = (f'v{vd}', f'v{vb}')
            value = f'_mm_div_ps(_mm_set1_ps(1), {ps(vb)})' if base == 'vrefp' else f'Vrsqrtefp({ps(vb)})'
            code = store_ps(vd, value)
        elif base in ('vmaxfp', 'vminfp'):
            self.vmx = True
            code = store_ps(vd, f'_mm_{base[1:4]}_ps({ps(va)}, {ps(vb)})')
        elif base == 'vslw':
            code = [f'{{ __m128i a = {si(va)}; __m128i b = {si(vb)}; '
                    f'__m128i shift = _mm_and_si128(b, _mm_set1_epi32(0x1F)); '
                    f'_mm_store_si128((__m128i*){v(vd)}.u8, SllvEpi32(a, shift)); }}']
        elif base in ('vsrw', 'vsraw'):
            field = 'u32' if base == 'vsrw' else 's32'
            code = [f'{v(vd)}.{field}[{i}] = {v(va)}.{field}[{i}] >> ({v(vb)}.u8[{i * 4}] & 0x1F);' for i in range(4)]
        elif name in ('vcfux', 'vcuxwfp128'):
            self.vmx = True
            operands = (f'v{vd}', f'v{vb}', str(uimm))
            converted = f'CvtEpu32Ps({si(vb, "u32")})'
            if uimm:
                scale = struct.unpack('<I', struct.pack('<f', 2.0 ** -uimm))[0]
                converted = f'_mm_mul_ps({converted}, _mm_castsi128_ps(_mm_set1_epi32(int(0x{scale:X}))))'
            code = store_ps(vd, converted)
        elif name in ('vctsxs', 'vcfpsxws128'):
            self.vmx = True
            operands = (f'v{vd}', f'v{vb}', str(uimm))
            value = f'_mm_mul_ps({ps(vb)}, _mm_set1_ps({1 << uimm}))' if uimm else ps(vb)
            code = store_si(vd, f'Vctsxs({value})', 's32')
        elif name == 'vupkd3d128':
            operands = (f'v{vd}', f'v{vb}', str(uimm))
            code = self.unpack_d3d(vd, vb, uimm >> 2)
        elif base in ('vcmpeqfp', 'vcmpgefp', 'vcmpgtfp'):
            self.vmx = True
            code = store_ps(vd, f'_mm_cmp{base[4:6]}_ps({ps(va)}, {ps(vb)})')
        elif base == 'vcmpequw':
            code = store_si(vd, f'_mm_cmpeq_epi32({si(va, "u32")}, {si(vb, "u32")})')
        elif base == 'vcmpbfp':
            self.vmx = True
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
            self.vmx = True
            operands = (f'v{vd}', f'v{vb}', str(uimm))
            value = f'_mm_mul_ps({ps(vb)}, _mm_set1_ps({1 << uimm}))' if uimm else ps(vb)
            code = store_si(vd, f'Vctuxs({value})', 'u32')
        elif name == 'vpkd3d128':
            self.vmx = True
            form, mask, shift = (w >> 18) & 7, (w >> 16) & 3, (w >> 6) & 3
            operands = (f'v{vd}', f'v{vb}', str(form), str(mask), str(shift))
            code = self.pack_d3d(vd, vb, form, mask, shift)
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
            self.vmx = True
            operands = (f'v{vd}', f'v{vb}')
            mode = {'vrfin': 'NEAREST_INT', 'vrfiz': 'ZERO', 'vrfip': 'POS_INF', 'vrfim': 'NEG_INF'}[base]
            code = store_ps(vd, f'_mm_round_ps({ps(vb)}, _MM_FROUND_TO_{mode} | _MM_FROUND_NO_EXC)')
        elif base in ('vexptefp', 'vlogefp'):
            self.vmx = True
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
        self.mnemonic, self.operands = name, operands
        return code

    @staticmethod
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

    @staticmethod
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

    @staticmethod
    def vector_memory(mnemonic, vd, ra, rb):
        """A vector load or store: lvx / stvx at the 16-byte block, lvlx / lvrx the bytes before and after an unaligned
        address, stvewx one word, stvlx the bytes up to the block's end."""
        v = f'ctx.v{vd}'
        name = mnemonic[:-3] if mnemonic.endswith('128') else mnemonic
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
        if name == 'stvehx':
            return [f'ea = ({index}) & ~0x1;', f'Store16(base, ea, {v}.u16[7 - ((ea & 0xF) >> 1)]);']
        if name == 'stvlx':
            return [f'ea = {index};', f'{{ const VReg lanes = {v};',
                    'for (size_t i = 0; i < (16 - (ea & 0xF)); i++) Store8(base, ea + i, lanes.u8[15 - i]); }']
        if name == 'stvrx':
            return [f'ea = {index};', f'{{ const VReg lanes = {v};',
                    'for (size_t i = 0; i < (ea & 0xF); i++) Store8(base, ea - i - 1, lanes.u8[i]); }']
        if name in ('lvsl', 'lvsr'):
            table = 'VectorShiftTableL' if name == 'lvsl' else 'VectorShiftTableR'
            return [f'ea = {index};', f'_mm_store_si128((__m128i*){v}.u8, _mm_load_si128((__m128i*)&{table}[(ea & 0xF) * 16]));']
        raise Unsupported(f'vector {mnemonic}')

    @staticmethod
    def fused(xo, ra, frc, rb):
        """frA * frC + frB (xo 29), frA * frC - frB (28), -(frA * frC - frB) (30), the product and sum rounded once."""
        if xo == 29:
            return f'std::fma(ctx.f{ra}.f64, ctx.f{frc}.f64, ctx.f{rb}.f64)'
        difference = f'std::fma(ctx.f{ra}.f64, ctx.f{frc}.f64, -ctx.f{rb}.f64)'
        return difference if xo == 28 else f'-{difference}'

    @staticmethod
    def condition(bo, bi):
        """The statements before the branch (the count register's decrement) and its condition as C++, None for an
        unconditional branch. The count register is tested on its low word, as in the titles' 32-bit mode."""
        parts, decrement = [], []
        if not bo & 0x4:
            decrement.append('--ctx.ctr.u64;')
            parts.append(f'ctx.ctr.u32 {"==" if bo & 0x2 else "!="} 0')
        if not bo & 0x10:
            bit = f'ctx.cr{bi >> 2}.{CR_BITS[bi & 3]}'
            parts.append(bit if bo & 0x8 else f'!{bit}')
        return decrement, ' && '.join(parts) if parts else None


def decode_function(image, address, count, image_base=IMAGE_BASE):
    return decode_at(image, [address + 4 * i for i in range(count)], image_base)


def decode_at(image, addresses, image_base=IMAGE_BASE):
    """The instructions at addresses (the function's start first), bctr resolved to its jump table. A function that
    stores r1 to, or loads it from, memory other than the stack (setjmp, longjmp: a return that is not structured) raises
    Unsupported."""
    words = [word_at(image, image_base, a) for a in addresses]
    for a, w in zip(addresses, words):
        if w >> 26 in (32, 36, 58, 62) and (w >> 21) & 31 == 1 and (w >> 16) & 31 != 1:
            raise Unsupported(f'r1 saved to or loaded from memory off the stack at {a:08X} (setjmp / longjmp)')
    instructions = [Instruction(a, w) for a, w in zip(addresses, words)]
    for i in instructions:
        if i.word == BCTR:
            table = jump_table(image, image_base, i.address, addresses[0])
            if table:
                i.set_table(*table)
    mark_mmio(instructions)
    return instructions


_layouts = {}


def layout(image, image_base=IMAGE_BASE):
    """The image's `.pdata` function lengths in bytes ({start: bytes}) and its code regions (sorted (start, end) runs of
    its executable sections between two or more words 0 or 0xFFFFFFFF), from its PE headers; an image without them is
    one executable section without `.pdata`. Read once an image."""
    cached = _layouts.get(id(image))
    if cached and cached[0] is image and cached[4] == image_base:
        return cached[1:4]
    lengths, sections = {}, []
    if image[:2] == b'MZ':
        pe = struct.unpack_from('<I', image, 0x3C)[0]
        count, optional = struct.unpack_from('<H', image, pe + 6)[0], struct.unpack_from('<H', image, pe + 20)[0]
        for n in range(count):
            header = pe + 24 + optional + 40 * n
            name = image[header:header + 8].rstrip(b'\0')
            size, va = struct.unpack_from('<II', image, header + 8)
            flags = struct.unpack_from('<I', image, header + 36)[0]
            if name == b'.pdata':
                for k in range(size // 8):
                    begin, data = struct.unpack_from('>II', image, va + 8 * k)
                    if begin:
                        lengths[begin] = 4 * max(1, (data >> 8) & 0x3FFFFF)
            if flags & 0x20000000:
                sections.append((va, size))
    else:
        sections.append((0, len(image) & ~3))
    regions = []
    for va, size in sections:
        words = struct.unpack_from(f'>{size // 4}I', image, va)
        first, nulls = None, 0
        for k, w in enumerate(words):
            if w in (0, 0xFFFFFFFF):
                nulls += 1
                if first is not None and nulls == 2:
                    regions.append((image_base + va + 4 * first, image_base + va + 4 * (k - 1)))
                    first = None
            else:
                if first is None:
                    first = k
                nulls = 0
        if first is not None:
            regions.append((image_base + va + 4 * first, image_base + va + size))
    regions.sort()
    _layouts[id(image)] = (image, lengths, regions, [r[0] for r in regions], image_base)
    return lengths, regions, [r[0] for r in regions]


def branch_target(w, address):
    op = w >> 26
    if op == 18:
        return (s26(w) + (0 if w & 2 else address)) & 0xFFFFFFFF
    if op == 16:
        return (s14(w) + (0 if w & 2 else address)) & 0xFFFFFFFF
    return None


def discover(image, starts, entry):
    """The addresses of a function's instructions, in order, as its blocks reach them from its entry: a block runs from
    its start to a return, an unconditional branch, a bctr, or stops before a word 0 or 0xFFFFFFFF, and every
    internal branch or jump table target starts one. A target is internal when it lies in the function (its `.pdata`
    length, else its code region) and is no other function's start; a jump table target past that end extends it. A
    conditional branch's fall-through continues its block. Raises Unsupported outside the image's code regions."""
    lengths, regions, region_starts = layout(image)
    k = bisect.bisect_right(region_starts, entry) - 1
    if k < 0 or not regions[k][0] <= entry < regions[k][1]:
        raise Unsupported(f'function {entry:08X} outside the code regions')
    region_end = regions[k][1]
    end = entry + lengths[entry] if entry in lengths else region_end
    visited, queued, work = set(), {entry}, [entry]

    def internal(x):
        return entry <= x < end and (x == entry or x not in starts)

    def queue(x):
        if x not in visited and x not in queued:
            queued.add(x)
            work.append(x)

    while work:
        address = work.pop()
        while entry <= address < end and address not in visited:
            w = word_at(image, IMAGE_BASE, address)
            if w in (0, 0xFFFFFFFF):
                break
            visited.add(address)
            op, xo = w >> 26, (w >> 1) & 0x3FF
            if op in (16, 18) or (op == 19 and xo in (16, 528)):
                conditional = (op == 16 and (w >> 21) & 0x14 != 0x14) or (op == 19 and (w >> 21) & 31 != 20)
                target = branch_target(w, address)
                if w & 1 or (op == 19 and conditional):
                    pass
                elif w == 0x4E800020:
                    break
                elif op == 19 and xo == 528:
                    table = jump_table(image, IMAGE_BASE, address, entry)
                    for x in filter(None, table[1] if table else ()):
                        if x != entry and x in starts:
                            continue
                        if end <= x < region_end:
                            end = x + 4
                        queue(x)
                    break
                elif conditional:
                    if internal(target):
                        queue(target)
                else:
                    if target is not None and internal(target) and not import_thunk(image, target):
                        queue(target)
                    break
            address += 4
    return sorted(visited)


def import_thunk(image, address):
    """Whether address holds an import thunk as the XEX loader leaves it (find_import's words, any library)."""
    start = address - IMAGE_BASE
    if start < 0 or start + 16 > len(image):
        return False
    first, second, mtctr, bctr = struct.unpack('>4I', image[start:start + 16])
    return (mtctr, bctr) == (0x7D6903A6, 0x4E800420) and first >> 24 == 1 and second == first + 0x01000000


EIEIO = 0x7C0006AC
# The loads and stores whose access goes through ANY360_CPU_MM_LOADn / ANY360_CPU_MM_STOREn when their base may be
# a memory-mapped I/O address: (opcode, None) for the D and DS forms (DS: the low two bits 0), (31, xo) for the X forms.
MMIO_D_FORMS = {34, 40, 32, 38, 44, 36, 52, 54}
MMIO_DS_FORMS = {58, 62}
MMIO_X_FORMS = {87, 279, 23, 21, 790, 534, 215, 407, 151, 149, 918, 662, 247, 439, 183, 181, 663, 727, 983, 695}
MMIO_UPPER = set(range(0x7FC8, 0x7FD0)) | {0x7FEA}
MMIO_ACCESS = re.compile(r'\b(Load|Store)(8|16|32|64)\(base, ')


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


def word_at(image, image_base, address):
    start = address - image_base
    if start < 0 or start + 4 > len(image):
        return None
    return struct.unpack('>I', image[start:start + 4])[0]


def unconditional_end(w):
    """b, bl, blr, bctr (and their link forms), sc, tw, twi: where a scan back from a bctr stops."""
    op = w >> 26
    if op in (3, 17, 18):
        return True
    if op == 19 and (w >> 1) & 0x3FF in (16, 528):
        return (w >> 21) & 31 == 20
    return op == 31 and (w >> 1) & 0x3FF == 4


def written_register(w):
    """The register written by an instruction the index can come through, else None."""
    op, xo = w >> 26, (w >> 1) & 0x3FF
    if op == 21:
        return (w >> 16) & 31
    if op in (14, 15, 32, 34, 40):
        return (w >> 21) & 31
    if op == 31 and xo in (24, 28, 316, 444, 536, 792, 824):
        return (w >> 16) & 31
    if op == 31 and (xo in (23, 87, 279) or xo & 0x1FF in (40, 266)):
        return (w >> 21) & 31
    return None


def table_bound(image, image_base, bctr, index):
    """The entry count the bound check of the index register before bctr allows: `cmplwi` / `cmpwi` index,n gives
    n + 1, `clrlwi` index,n gives 2^(32 - n); None when the scan back meets an unconditional branch first."""
    address = bctr
    for _ in range(64):
        address -= 4
        w = word_at(image, image_base, address)
        if w is None or unconditional_end(w):
            return None
        op = w >> 26
        if op in (10, 11) and (w >> 16) & 31 == index:
            return (s16(w & 0xFFFF) + 1) & 0xFFFFFFFF
        if (op == 21 and (w >> 16) & 31 == index and (w >> 11) & 31 == 0 and (w >> 1) & 31 == 31
                and (w >> 6) & 31 > 0):
            return 1 << (32 - ((w >> 6) & 31))
    return None


def jump_table(image, image_base, bctr, function_start):
    """The jump table bctr dispatches through, as (index register, targets), else None (a tail call through ctr).

    The words before bctr, back to the first unconditional branch: the `mtctr` of the target, the `add` of a base and
    an offset and the `rlwinm` that scales the offset (followed to the loaded register), the indexed load (`lwzx`: the
    targets; `lhzx`, `lbzx`: offsets from the base), the `slwi` that scales the index (followed to the index register),
    and the `lis` / `addi` (or `ori`) pairs of the base (between the load and `mtctr`) and of the table (before the
    load); an offset table without a base takes its code region's start. The entries are read up to the bound check's
    count (table_bound), else up to 512 and stopping at the first entry at or past the function's end (its `.pdata`
    length, else its code region), and in both cases at the first that is not a word-aligned address in the function's
    code region at or after its start; an entry on a word 0 or 0xFFFFFFFF reads as 0 (a case that traps). With no
    entry it is a tail call. A table shorter than its bound check raises Unsupported."""
    ctr = index = final = None
    table = base = 0
    pending = {}
    kind, shift, loaded = 'words', 0, False
    address = bctr
    for _ in range(64):
        address -= 4
        w = word_at(image, image_base, address)
        if w is None or unconditional_end(w):
            break
        op, xo = w >> 26, (w >> 1) & 0x3FF
        rt, ra, rb = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        if ctr is None:
            if op == 31 and xo == 467 and (ra | (rb << 5)) != 8:
                ctr = rt
            continue
        if not loaded:
            if op == 31 and xo in (23, 87, 279) and rt == ctr:
                if xo == 23:
                    kind = 'words'
                elif kind != 'shifted bytes':
                    kind = 'bytes' if xo == 87 else 'halfwords'
                index = final = rb
                loaded = True
                continue
            if op == 31 and xo & 0x1FF == 266 and rt == ctr:
                ctr = rb if ra == ctr else ra
                continue
            if op == 21 and ra == ctr:
                shift = rb
                if shift:
                    kind = 'shifted bytes'
                ctr = rt
                continue
        if loaded and index is not None and written_register(w) == index:
            if op == 21 and rb > 0 and (w >> 6) & 31 == 0 and (w >> 1) & 31 == 31 - rb:
                index = final = rt
            else:
                index = None
        part = 'table' if loaded else 'base'
        current = table if loaded else base
        value = None
        if op == 15 and ra == 0:
            if current == 0:
                high = (w & 0xFFFF) << 16
                low = pending.pop(part + ' low', None)
                value = high if low is None else join(high, *low)
        elif (op == 14 and ra != 0) or (op == 24 and w != 0x60000000):
            low = (w & 0xFFFF, op == 14)
            if current == 0 and part + ' high' in pending:
                value = join(pending.pop(part + ' high'), *low)
            elif current == 0 and part + ' low' not in pending:
                pending[part + ' low'] = low
            elif current and current & 0xFFFF == 0:
                value = join(current, *low)
        if value is not None:
            if loaded:
                table = value
            else:
                base = value
    if ctr is None or not loaded or table == 0:
        return None
    count = table_bound(image, image_base, bctr, final)
    lengths, regions, region_starts = layout(image, image_base)
    k = bisect.bisect_right(region_starts, function_start) - 1
    region = regions[k] if k >= 0 and regions[k][0] <= function_start < regions[k][1] else (0, 0)
    function_end = function_start + lengths[function_start] if function_start in lengths else region[1]
    if kind != 'words' and base == 0:
        base = region[0]
    size = {'words': 4, 'halfwords': 2}.get(kind, 1)
    targets = []
    for n in range(512 if count is None else count):
        start = table - image_base + size * n
        if start < 0 or start + size > len(image):
            break
        entry = int.from_bytes(image[start:start + size], 'big')
        target = entry if kind == 'words' else (base + (entry << shift if kind == 'shifted bytes' else entry)) & 0xFFFFFFFF
        if target & 3:
            break
        if target == 0 or not region[0] <= target < region[1]:
            if target and word_at(image, image_base, target) in (0, 0xFFFFFFFF):
                targets.append(0)
                continue
            break
        if target < function_start or (count is None and target >= function_end):
            break
        targets.append(0 if word_at(image, image_base, target) in (0, 0xFFFFFFFF) else target)
    if not targets:
        return None
    if count is not None and len(targets) < count:
        raise Unsupported(f'jump table at {bctr:08X} shorter than its bound check')
    return final, targets


def join(high, low, added):
    return (high + s16(low)) & 0xFFFFFFFF if added else high | low


HELPERS = (
    # name, opcode of each word, base register, offset of register n, the words after r31 / f31
    ('SaveGprLr', 62, 1, lambda n: -(8 * (32 - n) + 8), (0x9181FFF8, 0x4E800020)),
    ('RestGprLr', 58, 1, lambda n: -(8 * (32 - n) + 8), (0x8181FFF8, 0x7D8803A6, 0x4E800020)),
    ('SaveFpr', 54, 12, lambda n: -8 * (32 - n), (0x4E800020,)),
    ('RestFpr', 50, 12, lambda n: -8 * (32 - n), (0x4E800020,)),
)


def find_helper(image, address):
    """The PowerPC ABI's register save or restore helper entered at address, as (name, first register), else None:
    __savegprlr_n / __restgprlr_n store or load r_n..r31 below r1 and lr (through r12) at r1 - 8, __savefpr_n /
    __restfpr_n f_n..f31 below r12."""
    start = address - IMAGE_BASE
    if start < 0 or start + 4 > len(image):
        return None
    first = struct.unpack('>I', image[start:start + 4])[0]
    for name, op, base, offset, tail in HELPERS:
        n = (first >> 21) & 31
        if first >> 26 != op or n < 14:
            continue
        expected = [(op << 26) | (r << 21) | (base << 16) | (offset(r) & 0xFFFF) for r in range(n, 32)] + list(tail)
        words = struct.unpack(f'>{len(expected)}I', image[start:start + 4 * len(expected)])
        if list(words) == expected:
            return name, n
    return find_vmx_helper(image, address)


def find_vmx_helper(image, address):
    """__savevmx_n / __restvmx_n entered at address, as (SaveVmx / RestVmx, n), else None: for each v_n..v31 (n 14-31)
    or v_n..v127 (n 64-127), `li r11,-16 * (32 - n)` (or 128 - n) and stvx / lvx (stvx128 / lvx128) at r11 + r12, then
    blr."""
    start = address - IMAGE_BASE
    if start < 0 or start + 12 > len(image):
        return None
    li, access = struct.unpack('>2I', image[start:start + 8])
    if li >> 16 != 0x3960:
        return None
    for name, xo, xo128 in (('SaveVmx', 231, 0x1C3), ('RestVmx', 103, 0x0C3)):
        for top, word in ((32, lambda r: (31 << 26) | (r << 21) | (11 << 16) | (12 << 11) | (xo << 1)),
                          (128, lambda r: (4 << 26) | ((r & 31) << 21) | (((r >> 5) & 3) << 2) | (11 << 16) | (12 << 11) | xo128)):
            n = top + s16(li & 0xFFFF) // 16
            if not (14 if top == 32 else 64) <= n < top or access != word(n):
                continue
            expected = [w for r in range(n, top) for w in (0x39600000 | (-16 * (top - r) & 0xFFFF), word(r))] + [0x4E800020]
            words = struct.unpack(f'>{len(expected)}I', image[start:start + 4 * len(expected)])
            if list(words) == expected:
                return name, n
    return None


def import_libraries(xex):
    """The names of the libraries an XEX2 file imports from (its import libraries header, 0x000103FF), in the order its
    import records number them, without their extension: ('xboxkrnl', 'xam')."""
    data = Path(xex).read_bytes()
    if data[:4] != b'XEX2':
        raise SystemExit(f'ppc_translate: {xex}: not an XEX2 file')
    count = struct.unpack_from('>I', data, 0x14)[0]
    headers = dict(struct.unpack_from('>II', data, 0x18 + 8 * i) for i in range(count))
    at = headers.get(0x000103FF)
    if at is None:
        return ()
    _, strings, libraries = struct.unpack_from('>III', data, at)
    names = [n.decode('ascii').rsplit('.', 1)[0] for n in data[at + 12:at + 12 + strings].split(b'\0') if n]
    order, offset = [], at + 12 + strings
    for _ in range(libraries):
        size = struct.unpack_from('>I', data, offset)[0]
        order.append(names[struct.unpack_from('>H', data, offset + 36)[0]])
        offset += size
    return tuple(order)


def find_import(image, address, libraries):
    """The import whose thunk is at address, as (library, ordinal), else None: the XEX loader's words
    0x01LLOOOO 0x02LLOOOO (library LL of libraries, ordinal OOOO), then mtctr r11; bctr."""
    start = address - IMAGE_BASE
    if not libraries or start < 0 or start + 16 > len(image):
        return None
    first, second, mtctr, bctr = struct.unpack('>4I', image[start:start + 16])
    if (mtctr, bctr) != (0x7D6903A6, 0x4E800420) or first >> 24 != 1 or second != first + 0x01000000:
        return None
    library = (first >> 16) & 0xFF
    return (libraries[library], first & 0xFFFF) if library < len(libraries) else None


# The XDK C runtime's setjmp and longjmp, by their first words: (word, mask) pairs. setjmp: lis r4 / lwz r0 of its
# hook's address, cmpwi r0,0; mtctr r0; bnectr; mflr r0; mfcr r4; stfd f14,0(r3); stfd f15,8(r3); stfd f16,16(r3).
# longjmp: mflr r0; stwu r1,-80(r1); stw r0,8(r1); mr r6,r4; cmpwi r4,0; lwz r0,0x138(r3); cmpwi cr1,r0,0; mr r7,r3;
# li r5,0; bne +8; li r6,1; bne cr1 (any displacement).
JUMPS = (
    ('setjmp', ((0x3C800000, 0xFFFF0000), (0x80040000, 0xFFFF0000), (0x2C000000, ~0), (0x7C0903A6, ~0),
                (0x4C820420, ~0), (0x7C0802A6, ~0), (0x7C800026, ~0), (0xD9C30000, ~0), (0xD9E30008, ~0),
                (0xDA030010, ~0))),
    ('longjmp', ((0x7C0802A6, ~0), (0x9421FFB0, ~0), (0x90010008, ~0), (0x7C862378, ~0), (0x2C040000, ~0),
                 (0x80030138, ~0), (0x2C800000, ~0), (0x7C671B78, ~0), (0x38A00000, ~0), (0x40820008, ~0),
                 (0x38C00001, ~0), (0x40860000, 0xFFFF0003))),
)


def find_jump(image, address, image_base=IMAGE_BASE):
    """'setjmp' or 'longjmp' when the C runtime's function of that name starts at address, else None."""
    start = address - image_base
    for name, words in JUMPS:
        if start < 0 or start + 4 * len(words) > len(image):
            continue
        found = struct.unpack(f'>{len(words)}I', image[start:start + 4 * len(words)])
        if all(w & mask & 0xFFFFFFFF == want for w, (want, mask) in zip(found, words)):
            return name
    return None


def jump_call(kind, address):
    """A call to setjmp or longjmp at address: the host's, through ANY360_CPU_SETJMP(buffer) (a host setjmp keyed by
    the guest buffer's address, which returns twice) and ANY360_CPU_LONGJMP(ctx, base, buffer, value); the context as
    setjmp saw it comes back when it returns from a longjmp, r3 the value."""
    if kind == 'setjmp':
        return [f'ctx.lr = 0x{address + 4:X};', 'env = ctx;', 'temp.s64 = ANY360_CPU_SETJMP(ctx.r3.u32);',
                'if (temp.s64 != 0) ctx = env;', 'ctx.r3 = temp;']
    return [f'ctx.lr = 0x{address + 4:X};', 'ANY360_CPU_LONGJMP(ctx, base, ctx.r3.u32, ctx.r4.s32);']


def tail_calls(instructions, starts, helpers=None, imports=None):
    """The branches (not calls) of a function to another function's start, a branch to its own start being a loop.
    Any other branch has to land on one of the function's instructions."""
    begin = instructions[0].address
    own = {i.address for i in instructions}
    tails = []
    for i in instructions:
        if i.target is None or i.call or i.target == begin:
            continue
        if i.target in starts or (helpers and i.target in helpers) or (imports and i.target in imports):
            tails.append(i)
        elif i.target not in own:
            raise Unsupported(f'branch out of the function to {i.target:08X}, not a function start')
    return tails


def import_call(imported):
    return f'ANY360_CPU_CALL_IMPORT(ctx, base, {imported[0]}, {imported[1]})'


RESERVATION_OPS = {20, 84, 150, 214}
KEEP_GLOBAL_LOCK = False
IMPURE = ('Load', 'Store', 'Raw(', 'sub_', 'ANY360_CPU_', 'atomic_thread_fence', 'return', 'memset', 'switch', 'fpscr',
          'Save', 'Rest')


def is_mfmsr(i):
    return i.word >> 26 == 31 and (i.word >> 1) & 0x3FF == 83


def mtmsrd_source(i):
    """The source register of `mtmsrd rS,1`, else None."""
    if i.word >> 26 == 31 and (i.word >> 1) & 0x3FF == 178 and (i.word >> 16) & 31 == 1:
        return (i.word >> 21) & 31
    return None


def reservation_sections(instructions):
    """The global lock sections that hold nothing but a reservation: `mfmsr rX; mtmsrd r13,1`, then code reached from
    there up to each `mtmsrd rX,1` that closes it, made only of lwarx / ldarx / stwcx. / stdcx., register arithmetic,
    compares and branches inside the section. Sections that share code (a failure path two of them branch to) are
    taken together, when they all save into the same register: none of them is entered from anywhere but its own
    `mfmsr`. Returns [(mfmsr, opening, closings)]."""
    index = {i.address: n for n, i in enumerate(instructions)}
    candidates = []
    for n, opening in enumerate(instructions[1:], 1):
        read = instructions[n - 1]
        if mtmsrd_source(opening) != 13 or not is_mfmsr(read):
            continue
        saved = (read.word >> 21) & 31
        body, closings, todo, pure = set(), set(), [n + 1], saved != 13
        while todo and pure:
            k = todo.pop()
            if k in body or k in closings:
                continue
            if k >= len(instructions):
                pure = False
                break
            i = instructions[k]
            if mtmsrd_source(i) == saved:
                closings.add(k)
                continue
            reservation = i.word >> 26 == 31 and (i.word >> 1) & 0x3FF in RESERVATION_OPS
            if (i.call or i.indirect or i.table or i.fpu or i.vmx or
                    (not reservation and any(word in c for c in i.code for word in IMPURE))):
                pure = False
                break
            body.add(k)
            if not i.ends:
                todo.append(k + 1)
            if i.target is not None:
                if i.target not in index:
                    pure = False
                    break
                todo.append(index[i.target])
        kinds = {(instructions[k].word >> 1) & 0x3FF for k in body if instructions[k].word >> 26 == 31}
        good = pure and bool(closings) and bool(kinds & {20, 84}) and bool(kinds & {150, 214})
        candidates.append([n, saved, body | closings | {n}, sorted(closings), good])
    groups = []
    for c in candidates:
        joined = [g for g in groups if any(c[2] & other[2] for other in g)]
        for g in joined:
            groups.remove(g)
        groups.append([c] + [other for g in joined for other in g])
    sections = []
    for group in groups:
        if not all(c[4] for c in group) or len({c[1] for c in group}) != 1:
            continue
        inside = set().union(*(c[2] for c in group))
        openings = {c[0] for c in group}
        entered = any(k not in inside and not (k + 1 in openings and is_mfmsr(instructions[k])) and
                      ((instructions[k].target is not None and index.get(instructions[k].target) in inside) or
                       (k + 1 in inside and not instructions[k].ends))
                      for k in range(len(instructions)))
        if not entered:
            sections += [(c[0] - 1, c[0], c[3]) for c in group]
    return sorted(sections)


def free_reservation_sections(instructions):
    """Takes the global lock out of reservation_sections(): `mfmsr` reads the lock's state without waiting
    (ANY360_CPU_GLOBAL_LOCK_STATE()), the opening and closing `mtmsrd` keep their msr update. Their fences go too:
    `mfmsr` / `mtmsrd` order no storage access on the console (only `sync` / `lwsync` / `eieio` do, and the guest keeps
    those), and the section's `stwcx.` / `stdcx.` is a locked compare and swap, a full fence on x86-64."""
    fence = 'std::atomic_thread_fence(std::memory_order_seq_cst);'
    sections = [] if KEEP_GLOBAL_LOCK else reservation_sections(instructions)
    for read, opening, closings in sections:
        instructions[read].code = [c.replace('ANY360_CPU_CHECK_GLOBAL_LOCK()', 'ANY360_CPU_GLOBAL_LOCK_STATE()')
                                   for c in instructions[read].code if c != fence]
        for k in [opening] + closings:
            instructions[k].code = [c for c in instructions[k].code
                                    if c not in ('ANY360_CPU_ENTER_GLOBAL_LOCK();', 'ANY360_CPU_LEAVE_GLOBAL_LOCK();', fence)]
    return len(sections)


def function_body(name, instructions, starts=frozenset(), helpers=None, imports=None, jumps=None):
    helpers, imports, jumps = helpers or {}, imports or {}, jumps or {}
    free_reservation_sections(instructions)
    tails = tail_calls(instructions, starts, helpers, {**imports, **jumps})
    for i in tails:
        if jumps.get(i.target) == 'setjmp':
            raise Unsupported(f'branch to setjmp at {i.address:08X}: it would return from the frame it saves')
        callee = (f'{helpers[i.target][0]}(ctx, base, {helpers[i.target][1]})' if i.target in helpers
                  else import_call(imports[i.target]) if i.target in imports
                  else 'ANY360_CPU_LONGJMP(ctx, base, ctx.r3.u32, ctx.r4.s32)' if i.target in jumps
                  else f'sub_{i.target:08X}(ctx, base)')
        i.code = [c.replace(f'goto loc_{i.target:08X};', f'{{ {callee}; return; }}') for c in i.code]
    for i in instructions:
        if i.call and i.target in helpers:
            i.code = [c.replace(f'sub_{i.target:08X}(ctx, base)', f'{helpers[i.target][0]}(ctx, base, {helpers[i.target][1]})')
                      for c in i.code]
        elif i.call and i.target in imports:
            i.code = [c.replace(f'sub_{i.target:08X}(ctx, base)', import_call(imports[i.target])) for c in i.code]
        elif i.call and i.target in jumps:
            i.code = jump_call(jumps[i.target], i.address)
    targets = {i.target for i in instructions if i.target is not None and not i.call and i not in tails}
    begin = instructions[0].address
    own = {i.address for i in instructions}
    for i in instructions:
        for target in filter(None, i.table or ()):
            if target not in own or (target != begin and target in starts):
                raise Unsupported(f'jump table at {i.address:08X} to {target:08X}, not a label of the function')
            targets.add(target)
    for i, following in zip(instructions, instructions[1:] + [None]):
        if i.ends or (following is not None and following.address == i.address + 4):
            continue
        if following is None and (i.call or i.indirect):
            continue
        raise Unsupported('falls off its end' if following is None else f'falls off a block at {i.address:08X}')
    lines = [f'inline void {name}(Ctx& ctx, const Memory& base) {{']
    if any('ea =' in c for i in instructions for c in i.code):
        lines.append('  uint32_t ea;')
    if any('temp.' in c for i in instructions for c in i.code):
        lines.append('  Reg temp{.u64 = 0};')
    if any(c == 'env = ctx;' for i in instructions for c in i.code):
        lines.append('  Ctx env{};')
    if any('vTemp' in c for i in instructions for c in i.code):
        lines.append('  VReg vTemp{.u64 = {}};')
    mode = None
    for i in instructions:
        if i.address in targets:
            lines.append(f'loc_{i.address:08X}:')
            mode = None
        wanted = 'fpu' if i.fpu else 'vmx' if i.vmx else None
        if wanted and wanted != mode:
            change = 'disable' if wanted == 'fpu' else 'enable'
            lines.append(f'  ctx.fpscr.{change}FlushMode{"Unconditional" if mode else ""}();')
            mode = wanted
        lines += [f'  {c}' for c in i.code]
        if i.call or i.indirect:
            mode = None
    lines.append('}')
    return lines


def translate_tree(image, sizes, root, done, order, leaves, libraries=(), bound=None):
    """Translates root and, depth first, every function it calls, into order (callees first). With bound (a set
    of addresses), only the callees in bound are translated: a call to any other function becomes
    ANY360_CPU_CALL_EXTERNAL(ctx, base, <address>), the title's own function of that address."""
    if root in done:
        return
    if root not in sizes:
        raise Unsupported(f'call to {root:08X}, not a known function')
    instructions = decode_at(image, discover(image, sizes, root))
    helpers = {i.target: h for i in instructions if i.target is not None and (h := find_helper(image, i.target))}
    imports = {i.target: m for i in instructions
               if i.target is not None and i.target not in sizes and (m := find_import(image, i.target, libraries))}
    jumps = {i.target: j for i in instructions if i.target is not None and (j := find_jump(image, i.target))}
    callees = [i.target for i in instructions if i.call] + [
        i.target for i in tail_calls(instructions, sizes, helpers, {**imports, **jumps})]
    callees = [c for c in callees if c not in helpers and c not in imports and c not in jumps]
    if leaves and callees:
        raise Unsupported('not a leaf')
    external = set()
    if bound is not None:
        external = {c for c in callees if c not in bound}
        unknown = sorted(c for c in external if c not in sizes)
        if unknown:
            raise Unsupported(f'call to {unknown[0]:08X}, not a known function')
        callees = [c for c in callees if c in bound]
    done.add(root)
    mark = len(order)
    try:
        for callee in callees:
            translate_tree(image, sizes, callee, done, order, leaves, libraries, bound)
        body = function_body(f'sub_{root:08X}', instructions, sizes, helpers, imports, jumps)
        if external:
            body = [CALLEE.sub(lambda m: f'ANY360_CPU_CALL_EXTERNAL(ctx, base, {m.group(1)})'
                               if int(m.group(1), 16) in external else m.group(0), line) for line in body]
    except Unsupported:
        done.discard(root)
        drop_dependents(done, order, mark)
        raise
    order.append((root, body))


CALLEE = re.compile(r'\bsub_([0-9A-F]{8})\(ctx, base\)')


def drop_dependents(done, order, mark):
    """Removes from order[mark:] (and done) every function whose body calls a function that is not done, until none
    does: the functions of a call cycle translated while its failed member was still in progress."""
    while True:
        kept = [(a, body) for a, body in order[mark:]
                if all(int(c, 16) in done for line in body for c in CALLEE.findall(line))]
        if len(kept) == len(order) - mark:
            return
        for a, _ in order[mark:]:
            if all(a != k for k, _ in kept):
                done.discard(a)
        del order[mark:]
        order.extend(kept)


def header(source, what, namespace, bodies):
    out = [HEADER.format(source=source, what=what, namespace=namespace)]
    names = [name for name, _ in bodies]
    out += [f'inline void {n}(Ctx& ctx, const Memory& base);' for n in names]
    out.append('')
    for _, body in bodies:
        out += body + ['']
    out.append(f'}}  // namespace {namespace}')
    return '\n'.join(out) + '\n'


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
    parser.add_argument('--list', type=Path, help='writes the picked roots, one hex address a line')
    parser.add_argument('--bench-cases', action='store_true',
                        help='a cases file of benchmark blocks: no check that every covered instruction has a case')
    args = parser.parse_args()
    global KEEP_GLOBAL_LOCK
    KEEP_GLOBAL_LOCK = args.keep_global_lock

    if args.cases:
        text = args.cases.read_text(encoding='utf-8')
        tested = {item.split()[0].rstrip('.+-') for line in text.splitlines() if line.startswith('# ')
                  for item in line[2:].split(';') if item.strip()}
        untested = [m for m in COVERED_MNEMONICS if m not in tested]
        if untested and not args.bench_cases:
            raise SystemExit(f'ppc_translate: covered but in no case of {args.cases.name}: {", ".join(untested)}')
        lines = [line.split('#', 1)[0].strip() for line in text.splitlines()]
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
