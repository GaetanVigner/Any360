#!/usr/bin/env python3
"""The translated branches, traps, mfmsr and mftb as the functions layer/cpu/tests/cpu_flow_bench.cpp times, three ways:
- rexglue: the statements ReXGlue's recompiler writes, copied here from its builders (src/codegen/builders:
  control_flow.cpp, context.cpp emit_conditional_branch, system.cpp, helpers.h emitTrap);
- any360: tools/ppc's statements for the same word;
- hand: x86-64 written by hand (asm goto, so that the branch is a jcc), where one exists.
Writes <folder>/cpu_flow_forms.h: one function a form and the table of rows.

  python -I tools/flow_bench.py --out <folder>
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from ppc.common import BCTR  # noqa: E402
from ppc.instruction import Instruction  # noqa: E402

ADDRESS = 0x82000000
TARGET = ADDRESS + 16
LABEL = f'loc_{TARGET:08X}'
CR = 6
BITS = {'lt': 0, 'gt': 1, 'eq': 2, 'so': 3}
FORMS = ('rexglue', 'any360', 'hand')


def bc(bo, bi):
    return 16 << 26 | bo << 21 | bi << 16 | (TARGET - ADDRESS)


def bclr(bo, bi):
    return 19 << 26 | bo << 21 | bi << 16 | 16 << 1


def jcc(condition, operands, label):
    """An asm goto: `condition` sets the flags and jumps to %l[label]."""
    return f'__asm__ goto("{condition} %l[{label}]" : : {operands} : "cc", "memory" : {label});'


def hand_condition(bit, sense, ctr, label):
    """Jumps to `label` when the branch is taken. bit: a cr6 field or None; ctr: None, 'nz' or 'z'."""
    if ctr is None:
        return [jcc(f'cmpb $0, %0\\n\\t{"jne" if sense else "je"}', f'"m"(ctx.cr{CR}.{bit})', label)]
    count = 'decq (%0)\\n\\tcmpl $0, (%0)\\n\\t'
    if bit is None:
        return [jcc(count + ('jne' if ctr == 'nz' else 'je'), '"r"(&ctx.ctr.u64)', label)]
    skip = 'je' if ctr == 'nz' else 'jne'
    test = f'{count}{skip} 1f\\n\\tcmpb $0, %1\\n\\t{"jne" if sense else "je"} %l[{label}]\\n1:'
    return [f'__asm__ goto("{test}" : : "r"(&ctx.ctr.u64), "m"(ctx.cr{CR}.{bit}) : "cc", "memory" : {label});']


def row(name, word, rexglue, hand=None, tails=None, drive=None, modes='single', expect='all', any360=None):
    """A row: its statements a form; `tails` the hand form's labelled blocks; `expect` the calls that fall through:
    'bit' those whose drawn bit is 0, 'all' or 'none'."""
    return {'name': name, 'word': word, 'rexglue': rexglue,
            'any360': any360 if any360 is not None else Instruction(ADDRESS, word).code,
            'hand': hand, 'tails': tails or {}, 'drive': drive or [], 'modes': modes, 'expect': expect}


def conditional(name, bit, sense, ctr=None, to_return=False):
    """A conditional branch to a label of the function, or a conditional return."""
    bi = CR * 4 + BITS[bit] if bit else 0
    if bit is None:
        bo = 16 if ctr == 'nz' else 18
    elif ctr is None:
        bo = 12 if sense else 4
    else:
        bo = (8 if sense else 0) | (2 if ctr == 'z' else 0)
    if name.endswith('-'):  # the hint "unlikely": BO's at = 10
        bo |= 2 if ctr is None else 8
    word = (bclr if to_return else bc)(bo, bi)

    parts = []
    if ctr:
        parts.append(f'ctx.ctr.u32 {"!=" if ctr == "nz" else "=="} 0')
    if bit:
        parts.append(f'{"" if sense else "!"}ctx.cr{CR}.{bit}')
    condition = ' && '.join(parts)
    rexglue = ['--ctx.ctr.u64;'] if ctr else []
    rexglue.append(f'if ({condition}) return;' if to_return else f'if ({condition}) goto {LABEL};')

    # The bit drawn is "taken": the context is set so that it is, without a branch of the driver's own.
    drive = []
    if bit:
        drive.append(f'ctx.cr{CR}.{bit} = uint8_t(bit ^ {0 if sense else 1}u);')
        if ctr:
            drive.append(f'ctx.ctr.u64 = {2 if ctr == "nz" else 1};')
    else:
        drive.append('ctx.ctr.u64 = 1u + bit;' if ctr == 'nz' else 'ctx.ctr.u64 = 2u - bit;')

    label = 'leave' if to_return else LABEL
    tails = {'leave': ['return;']} if to_return else {LABEL: ['ANY360_TAKEN("taken");']}
    return row(name, word, rexglue, hand_condition(bit, sense, ctr, label), tails, drive, 'conditional', 'bit')


def trap(name, word, register, width, value):
    compare = f'ctx.r{register}.s{width} == {value}{"ll" if width == 64 else ""}'
    unsigned = (f'ctx.r{register}.u{width} < 0{"ull" if width == 64 else "u"}' if value == 0 else
                f'ctx.r{register}.u{width} > {(1 << width) - 1}{"ull" if width == 64 else "u"}')
    suffix, field = ('q', 'u64') if width == 64 else ('l', 'u32')
    return row(name, word, [f'if ({compare} || {unsigned}) ppc_trap(ctx, base, 0);'],
               [jcc(f'cmp{suffix} ${value}, %0\\n\\tje', f'"m"(ctx.r{register}.{field})', 'trapped')],
               {'trapped': ['ppc_trap(ctx, base, 0);']},
               # Never 0 and never all ones: the trap is not taken.
               [f'ctx.r{register}.u64 = (state | 2u) & 0x7FFFFFFFu;'], 'trap')


# TO of each condition of the extended mnemonics, '' the base mnemonics' (no extended name), and the jcc that takes it.
TRAP_TO = {'': 3, 'eq': 4, 'ge': 12, 'gt': 8, 'le': 20, 'lt': 16, 'ne': 24, 'lge': 5, 'lgt': 1, 'lle': 6, 'llt': 2,
           'lng': 6, 'lnl': 5, 'ng': 20, 'nl': 12}
TRAP_JCC = {1: 'ja', 2: 'jb', 3: 'jne', 4: 'je', 5: 'jae', 6: 'jbe', 8: 'jg', 12: 'jge', 16: 'jl', 20: 'jle', 24: 'jne'}
TRAP_NAMES = ['td', 'tdi', 'tw'] + [t + c for t in ('td', 'tw') for c in 'eq ge gt le lge lgt lle llt lt ne'.split()] + [
    f'{t}{c}i' for t in ('td', 'tw') for c in 'eq ge gt le lge lgt lle llt lng lnl lt ne ng nl'.split()
    if f'{t}{c}i' not in ('tdlgei', 'tdllei', 'twlgei', 'twllei')]


def any_trap(name):
    """A conditional trap of r11 against r10 or against 5, with operands that do not take it."""
    width = 64 if name[1] == 'd' else 32
    immediate = len(name) > 2 and name.endswith('i')
    to = TRAP_TO[name[2:-1] if immediate else name[2:]]
    if immediate:
        word = (2 if width == 64 else 3) << 26 | to << 21 | 11 << 16 | 5
    else:
        word = 31 << 26 | to << 21 | 11 << 16 | 10 << 11 | (68 if width == 64 else 4) << 1

    def taken(a, b):
        return bool(to & 20 and a < b and to & 16) or bool(to & 8 and a > b) or bool(to & 4 and a == b) or \
            bool(to & 2 and a < b) or bool(to & 1 and a > b)

    a, b = next(pair for pair in ((5, 5), (4, 5), (6, 5)) if not taken(*pair))
    signed, unsigned = f'ctx.r11.s{width}', f'ctx.r11.u{width}'
    right = (f'5{"ll" if width == 64 else ""}', f'5{"ull" if width == 64 else "u"}') if immediate else \
        (f'ctx.r10.s{width}', f'ctx.r10.u{width}')
    tests = ((16, signed, '<', right[0]), (8, signed, '>', right[0]), (4, signed, '==', right[0]),
             (2, unsigned, '<', right[1]), (1, unsigned, '>', right[1]))
    condition = ' || '.join(f'{x} {op} {y}' for bit, x, op, y in tests if to & bit)
    suffix, field = ('q', 'u64') if width == 64 else ('l', 'u32')
    if immediate:
        hand = jcc(f'cmp{suffix} $5, %0\\n\\t{TRAP_JCC[to]}', f'"m"(ctx.r11.{field})', 'trapped')
        drive = [f'ctx.r11.u64 = {a}u;']
    else:
        hand = jcc(f'cmp{suffix} %1, %0\\n\\t{TRAP_JCC[to]}', f'"m"(ctx.r11.{field}), "r"(ctx.r10.{field})', 'trapped')
        drive = [f'ctx.r11.u64 = {a}u;', f'ctx.r10.u64 = {b}u;']
    return row(name, word, [f'if ({condition}) ppc_trap(ctx, base, 0);'], [hand],
               {'trapped': ['ppc_trap(ctx, base, 0);']}, drive, 'trap')


def jump_table():
    targets = [ADDRESS + 0x100 + 16 * k for k in range(8)]
    switch = Instruction(ADDRESS, BCTR)
    switch.set_table(11, targets)
    rexglue = ['switch (ctx.r11.u32) {']
    for k, target in enumerate(targets):
        rexglue += [f'case {k}:', f'goto loc_{target:08X};']
    rexglue += ['default:', '__builtin_trap();', '}']
    return row('bctr (table of 8)', BCTR, rexglue, any360=switch.code,
               drive=['ctx.r11.u64 = ((state >> 8) & 7u) * bit;'], modes='table', expect='none')


def rows():
    out = [
        row('b', 18 << 26 | (TARGET - ADDRESS), [f'goto {LABEL};'], expect='none'),
        row('blr', 0x4E800020, ['return;'], expect='none'),
        row('bl (and the return)', 18 << 26 | (TARGET - ADDRESS) | 1,
            [f'ctx.lr = 0x{ADDRESS + 4:X};', f'sub_{TARGET:08X}(ctx, base);']),
    ]
    senses = (('beq', 'eq', True), ('bne', 'eq', False), ('blt', 'lt', True), ('bge', 'lt', False), ('bgt', 'gt', True),
              ('ble', 'gt', False), ('bso', 'so', True), ('bns', 'so', False))
    out += [conditional(name, bit, sense) for name, bit, sense in senses]
    out += [conditional(name + '-', bit, sense) for name, bit, sense in senses]
    out += [conditional('bdnz-', None, True, 'nz'), conditional('bdz-', None, True, 'z')]
    out += [conditional('bdnz', None, True, 'nz'), conditional('bdz', None, True, 'z'),
            conditional('bdnzf', 'eq', False, 'nz'), conditional('bdnzt', 'eq', True, 'nz'),
            conditional('bdzf', 'eq', False, 'z')]
    out += [conditional(name + 'lr', bit, sense, to_return=True) for name, bit, sense in senses]
    out.append(conditional('bdzlr', None, True, 'z', to_return=True))

    # bnectr: the count register's tail call when cr6 is not equal; the callee is the harness's stand-in in every form.
    out.append(row('bnectr', 19 << 26 | 4 << 21 | (CR * 4 + 2) << 16 | 528 << 1,
                   [f'if (!ctx.cr{CR}.eq) {{', 'REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);', 'return;', '}'],
                   [jcc('cmpb $0, %0\\n\\tje', f'"m"(ctx.cr{CR}.eq)', 'call')],
                   {'call': ['ANY360_CPU_CALL_INDIRECT(ctx, base, ctx.ctr.u32);']},
                   [f'ctx.cr{CR}.eq = uint8_t(bit ^ 1u);'], 'conditional', 'bit'))
    out.append(jump_table())
    # The indirect branches through the same stand-in: the dispatch itself is not in them.
    out.append(row('bctr (tail call)', BCTR, ['REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);', 'return;'], expect='none'))
    link = f'ctx.lr = 0x{ADDRESS + 4:X};'
    out.append(row('bctrl', BCTR | 1, [link, 'REX_CALL_INDIRECT_FUNC(ctx.ctr.u32);']))
    out.append(row('blrl', 0x4E800021, ['{ auto old_lr = ctx.lr;', link, 'REX_CALL_INDIRECT_FUNC(uint32_t(old_lr)); }']))

    out += [trap('twllei', 0x0CDD0000, 29, 32, 0), trap('twlgei', 0x0CABFFFF, 11, 32, -1),
            trap('tdllei', 0x08CA0000, 10, 64, 0), trap('tdlgei', 0x08ABFFFF, 11, 64, -1)]

    out += [any_trap(name) for name in TRAP_NAMES]
    out.append(row('mfctr', 0x7D2902A6, ['ctx.r9.u64 = ctx.ctr.u64;'],
                   ['__asm__ volatile("movq %1, %%rax\\n\\tmovq %%rax, %0" : "=m"(ctx.r9.u64) : "m"(ctx.ctr.u64) : "rax");']))
    out.append(conditional('bdnzlr', None, True, 'nz', to_return=True))

    # twi 31, r0, imm: it always traps.
    out.append(row('twi', 0x0FE00016, ['ppc_trap(ctx, base, 22);']))

    fence = 'std::atomic_thread_fence(std::memory_order_seq_cst);'
    mfmsr, msr_word = [fence, 'ctx.r9.u64 = REX_CHECK_GLOBAL_LOCK();'], 0x7D2000A6
    out.append(row('mfmsr', msr_word, mfmsr,
                   ['__asm__ volatile("lock orl $0, (%%rsp)" : : : "memory", "cc");',
                    'ctx.r9.u64 = ppc_global_lock_count_().load(std::memory_order_relaxed) ? 0 : 0x8000;']))
    # As tools/ppc/flow.py free_reservation_sections rewrites the mfmsr of a section that holds only a reservation.
    section = [c.replace('ANY360_CPU_CHECK_GLOBAL_LOCK()', 'ANY360_CPU_GLOBAL_LOCK_STATE()')
               for c in Instruction(ADDRESS, msr_word).code if c != fence]
    out.append(row('mfmsr (reservation)', msr_word, mfmsr, any360=section))

    for name, word, shift in (('mftb', 0x7D4C42E6, ''), ('mftbu', 0x7D4D42E6, ' >> 32')):
        rexglue = [f'ctx.r10.u64 = REX_QUERY_TIMEBASE(){shift};']
        hand = [f'ctx.r10.u64 = TscTicks(){shift};']
        out.append(row(name, word, rexglue, hand))
    # The same word with the layer's time base on the processor's counter (the cvar any360_time_base_processor).
    out.append(row('mftb (processor)', 0x7D4C42E6, ['ctx.r10.u64 = REX_QUERY_TIMEBASE();'],
                   any360=['ctx.r10.u64 = CounterTimeBase();']))
    return out


def function(name, code, tails):
    """One form as a function: its statements, the fall-through mark, then the blocks its gotos name."""
    blocks = dict(tails)
    for label in re.findall(r'\bgoto (loc_[0-9A-F]+);', '\n'.join(code)):
        blocks.setdefault(label, [f'ANY360_TAKEN("{label}");'])
    out = [f'[[gnu::noinline]] void {name}(PPCContext& __restrict ctx, [[maybe_unused]] uint8_t* base) {{']
    out += ['  ' + line for line in code]
    out += ['  ANY360_FALL;', '  return;']
    for label, lines in blocks.items():
        out.append(f'{label}:')
        out += ['  ' + line for line in lines]
        out.append('  return;')
    return out + ['}']


def header(table):
    out = ['// Generated by tools/flow_bench.py, included by layer/cpu/tests/cpu_flow_bench.cpp.', '#pragma once', '']
    entries = []
    for i, r in enumerate(table):
        out.append(f'// {r["name"]}: 0x{r["word"]:08X}')
        out.append(f'inline void drive_{i}([[maybe_unused]] PPCContext& ctx, [[maybe_unused]] uint32_t bit, '
                   '[[maybe_unused]] uint32_t state) {')
        out += ['  ' + line for line in r['drive']] + ['}']
        forms = []
        for form in FORMS:
            code = r[form]
            if code is None:
                forms.append('nullptr')
                continue
            name = f'row_{i}_{form}'
            out += function(name, code, r['tails'] if form == 'hand' else {})
            forms.append('&' + name)
        out.append('')
        entries.append(f'    {{"{r["name"]}", &Sample<&drive_{i}>, {{{", ".join(forms)}}}, Modes::{r["modes"]}, '
                       f'Expect::{r["expect"]}}},')
    out += ['inline constexpr Row kTable[] = {', *entries, '};', '']
    return '\n'.join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    table = rows()
    (args.out / 'cpu_flow_forms.h').write_text(header(table), encoding='utf-8')
    # The hooks are the only names that differ where both expand to the same thing (cpu_flow_bench.cpp's macros).
    def text(code):
        code = ''.join(code).replace('ANY360_CPU_CHECK_GLOBAL_LOCK', 'REX_CHECK_GLOBAL_LOCK')
        code = code.replace('ANY360_CPU_CALL_INDIRECT(ctx, base, ', 'REX_CALL_INDIRECT_FUNC(')
        code = code.replace('ANY360_CPU_TRAP', 'ppc_trap').replace('case', ';case').replace('default', ';default')
        return re.sub(r'[\s;{}]', '', code)
    same = [r['name'] for r in table if text(r['rexglue']) == text(r['any360'])]
    print(f'flow_bench: {len(table)} rows, {sum(1 for r in table if r["hand"])} with a hand form, '
          f'{len(same)} where ReXGlue and Any360 are the same statements')
    print('flow_bench: the rows that differ: ' + ', '.join(r['name'] for r in table if r['name'] not in same))


if __name__ == '__main__':
    main()
