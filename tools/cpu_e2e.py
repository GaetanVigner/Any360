#!/usr/bin/env python3
"""The end-to-end check of tools/ppc_translate.py: a title's functions translated by Any360 from the XEX's PowerPC
words, beside the same functions as ReXGlue recompiled them (tools/ppc_model.py, on the same context), for
layer/cpu/tests to run both on the same inputs and compare every register and every byte of memory.

The functions are those both tools take (Any360's covered instructions; nothing the model leaves out), spread over the
title's address space: `count` of them, every k-th in address order; then, of any size, up to `aim` of those whose own
code calls each of the runtime's hooks (the global lock, the time base, a trap, an import), which every k-th rarely
picks; then `vector` more among those with vector instructions: one for each vector mnemonic they hold, the rest
spread over them; and every function the title binds (titles/<title>/cpu_bind.txt, tools/ppc_bind.py) that both tools
take; and every function with a reservation instruction (titles/<title>/cpu_reservation.txt,
tools/cpu_reservation_list.py) that both tools take, all of them bound in the bound set, which also takes the
listed functions left out only for a callee's older statements. A function whose recompilation, or a callee's, has statements of an older recompiler that give
other results than the current one (OLDER_RECOMPILER) is left out, and so is one whose recompilation runs the C
runtime's setjmp or longjmp as guest code (a title whose recompilation was not told their addresses), which the
translation turns into the host's. Stops when an instruction
the recompiled code names is not in ppc_translate.COVERED_MNEMONICS (the roadmap would not count it as translated), or
when a function's two versions differ in their steps or their floating-point mode changes. Writes
<out>/cpu_e2e_{translated,reference,table}.h, with ANY360_CPU_STEP() at each entry and label (a test bounds a run on made-up
data with it), ANY360_CPU_BLOCK(n) at each block of the translated functions (a test counts the blocks its states
reach) and, in the table, every translated function with its blocks and the constants its tree compares against (a
test draws states aimed at the blocks left unreached); and the same without steps or blocks, cpu_e2e_plain_*.h (the
bench times those).
Nothing of the title is kept in the repository: the headers are made in the build folder from the title's own files.

  python -I tools/cpu_e2e.py --title <title> --count <n> [--vector <n>] --out <folder>
"""
import argparse
import functools
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import ppc_model  # noqa: E402
import ppc_translate  # noqa: E402

# The two versions of a function are compared bit for bit: the translation with ReXGlue's results where the console's
# are others. Those results are proven one instruction at a time (cpu_instruction_tests, cpu_isa_tests).
ppc_translate.common.REFERENCE_RULES = True


# The statements of an older recompiler whose results differ from the current one's, which the translation follows:
# vmaddfp / vnmsubfp rounded twice, vmsum3fp128 / vmsum4fp128 through dpps (rounded after each step), vrsqrtefp as an
# exact 1 / sqrt, vpkd3d128's halves through an IEEE half's range (65504) instead of the GPU's.
OLDER_RECOMPILER = re.compile(r'simde_mm_add_ps\(simde_mm_mul_ps\(|simde_mm_sub_ps\(simde_mm_mul_ps\(|simde_mm_dp_ps\(|'
                              r'simde_mm_div_ps\(simde_mm_set1_ps\(1\), simde_mm_sqrt_ps\(|> 65504\.0f\)')


def support_facts(found, address, patterns):
    """Which of patterns (None: what the model does not take) a function's code holds, and the functions it calls;
    None for a function the recompiled code lacks."""
    body = found.get(address)
    if body is None:
        return None
    code = [line for line in body.splitlines() if not line.strip().startswith('//')]
    held = frozenset(p for p in patterns if any(p.search(line) if p else ppc_model.unsupported(line) for line in code))
    return held, tuple(c for c in re.findall(r'\bsub_([0-9A-F]{8})\(ctx, base\)', body) if c != address)


def supported_by_model(facts, address, pattern=None, seen=None):
    seen = set() if seen is None else seen
    if address in seen:
        return True
    seen.add(address)
    fact = facts(address)
    if fact is None or pattern in fact[0]:
        return False
    return all(supported_by_model(facts, c, pattern, seen) for c in fact[1])


def translated_alone(image, sizes, address, libraries):
    # The aimed hooks a function's own translation holds and the functions it calls; None when it does not translate.
    order = []
    try:
        ppc_translate.translate_tree(image, sizes, address, set(), order, False, libraries, bound=set())
    except ppc_translate.Unsupported:
        return None
    own = '\n'.join(order[-1][1])
    return (frozenset(h for h in AIMED_HOOKS if h in own),
            tuple(a for a in (int(c, 16) for c in EXTERNAL.findall(own)) if a != address))


def tree_translates(alone, address):
    seen, pending = set(), [address]
    while pending:
        current = pending.pop()
        if current not in seen:
            seen.add(current)
            fact = alone(current)
            if fact is None:
                return False
            pending.extend(fact[1])
    return True


MNEMONIC = re.compile(r'^\s*// ([a-z][a-z0-9_.]*[+-]?)(?: |$)', re.M)
DEFINITION = re.compile(r'void (sub_[0-9A-F]{8})\(Ctx& ctx, const Memory& base\) \{')
FLUSHES = tuple(f'ctx.fpscr.{change}FlushMode{kind}();' for change in ('disable', 'enable')
                for kind in ('', 'Unconditional'))


def per_function(text, needle):
    """{function: occurrences of needle in its body}."""
    counts, name = {}, None
    for line in text.splitlines():
        m = DEFINITION.search(line)
        if m:
            name = m.group(1)
            counts[name] = 0
        elif name and needle in line:
            counts[name] += 1
    return counts


AIMED_HOOKS = ('ANY360_CPU_SETJMP', 'ANY360_CPU_LONGJMP', 'ANY360_CPU_GLOBAL_LOCK_STATE',
               'ANY360_CPU_CHECK_GLOBAL_LOCK', 'ANY360_CPU_ENTER_GLOBAL_LOCK', 'ANY360_CPU_LEAVE_GLOBAL_LOCK',
               'ANY360_CPU_QUERY_TIMEBASE', 'ANY360_CPU_TRAP', 'ANY360_CPU_CALL_IMPORT', 'ANY360_CPU_MM_')
EXTERNAL = re.compile(r'ANY360_CPU_CALL_EXTERNAL\(ctx, base, ([0-9A-F]{8})\)')
STEP = 'ANY360_CPU_STEP();'
ENTER = 'ANY360_CPU_ENTER();'
STEP_MACRO = ['#ifndef ANY360_CPU_STEP', '#define ANY360_CPU_STEP()', '#define ANY360_CPU_ENTER()',
              '#define ANY360_CPU_UNREACHABLE() __builtin_trap()', '#endif']
LABEL = re.compile(r'loc_[0-9A-F]{8}:')
ENTRY = re.compile(r'(?:inline|ANY360_CPU_E2E_LINKAGE) void sub_[0-9A-F]{8}\(Ctx& ctx, const Memory& base\) \{')


def with_steps(text):
    """The header with ANY360_CPU_STEP() at each function's entry and each label, and ANY360_CPU_ENTER() at each entry: a
    test bounds the run of a function on made-up data, in steps and in call depth, by defining them (both versions pass
    the same steps and calls); empty otherwise. A trap the code cannot continue from (__builtin_trap(): a jump table
    entry or index out of the table) becomes ANY360_CPU_UNREACHABLE(), where a test stops the run as at its bound."""
    out = []
    for line in text.splitlines():
        out.append(line.replace('__builtin_trap();', 'ANY360_CPU_UNREACHABLE();'))
        if ENTRY.fullmatch(line):
            out += ['  ' + ENTER, '  ' + STEP]
        elif LABEL.fullmatch(line):
            out.append('  ' + STEP)
        elif line == '#pragma once':
            out += STEP_MACRO
    return '\n'.join(out) + '\n'


BLOCK_MACRO = ['#ifndef ANY360_CPU_BLOCK', '#define ANY360_CPU_BLOCK(n)', '#endif']
CALL = re.compile(r'\s+(sub_[0-9A-F]{8}|ANY360_CPU_CALL_INDIRECT|ANY360_CPU_CALL_IMPORT)\(')
CONDITIONAL_EXIT = re.compile(r'\s+if \(.*\) (goto loc_[0-9A-F]{8};|return;|\{ .*return; \})')
UNCONDITIONAL_EXIT = re.compile(r'\s+(goto loc_[0-9A-F]{8};|return;|\{ .*return; \})')
DEFINITION_START = re.compile(r'(?:inline|ANY360_CPU_E2E_LINKAGE) void (sub_[0-9A-F]{8})\(Ctx& ctx, const Memory& base\) \{')


def with_blocks(text):
    """The stepped translated header with ANY360_CPU_BLOCK(n) at the start of each block of its functions: at the
    entry and at each label (after their steps), and at the statement after a call or a branch that may leave. Returns
    the header and its blocks, [function, first line, last line, dead] with the returned header's 1-based lines; a
    block that follows an unconditional branch or a jump table's switch without a label between them is dead (no
    branch leads to it)."""
    out, blocks = [], []
    function, opening, in_switch = None, None, False

    def close():
        if blocks and blocks[-1][2] is None:
            blocks[-1][2] = len(out)

    for line in text.splitlines():
        stripped = line.strip()
        start = DEFINITION_START.fullmatch(line)
        if line == '#pragma once':
            out += [line] + BLOCK_MACRO
        elif start:
            function, opening = start.group(1), 'live'
            out.append(line)
        elif function is None or stripped in (STEP, ENTER):
            out.append(line)
        elif in_switch:
            out.append(line)
            if stripped == '}':
                in_switch, opening = False, 'dead'
        elif LABEL.fullmatch(line):
            close()
            opening = 'live'
            out.append(line)
        elif line == '}':
            close()
            function, opening = None, None
            out.append(line)
        else:
            if opening:
                close()
                out.append(f'  ANY360_CPU_BLOCK({len(blocks)});')
                blocks.append([function, len(out), None, opening == 'dead'])
                opening = None
            out.append(line)
            if stripped.startswith('switch ('):
                in_switch = True
            elif CALL.match(line) or CONDITIONAL_EXIT.fullmatch(line):
                opening = 'live'
            elif UNCONDITIONAL_EXIT.fullmatch(line):
                opening = 'dead'
    return '\n'.join(out) + '\n', blocks


SHARD_MACRO = ['#ifndef ANY360_CPU_E2E_LINKAGE', '#ifdef ANY360_CPU_E2E_SHARDS', '#define ANY360_CPU_E2E_LINKAGE',
               '#ifdef ANY360_CPU_E2E_SHARD_INDEX', '#define ANY360_CPU_E2E_SHARD(k) ((k) == ANY360_CPU_E2E_SHARD_INDEX)',
               '#else', '#define ANY360_CPU_E2E_SHARD(k) 0', '#endif', '#else', '#define ANY360_CPU_E2E_LINKAGE inline',
               '#define ANY360_CPU_E2E_SHARD(k) 1', '#endif', '#endif']
DECLARATION = re.compile(r'inline void (sub_[0-9A-F]{8})\(Ctx& ctx, const Memory& base\);')
DEFINITION_LINE = re.compile(r'inline void (sub_[0-9A-F]{8})\(Ctx& ctx, const Memory& base\) \{')


def shards(order, count):
    """{function name: shard} over count shards: the functions in translation order (each root after the callees it
    brought in), cut into runs of about the same size at a root's end, so a call tree mostly stays in one shard."""
    total = sum(len(body) for _, body in order) or 1
    out, size, shard = {}, 0, 0
    for a, body in order:
        out[f'sub_{a:08X}'] = shard
        size += len(body)
        if size * count >= total * (shard + 1) and shard < count - 1:
            shard += 1
    return out


def sharded(text, shard_of, count):
    """The header with its functions spread over count compile units: built with ANY360_CPU_E2E_SHARDS, a function is
    declared with external linkage and defined only in the unit whose ANY360_CPU_E2E_SHARD_INDEX is its shard (a unit
    without an index defines none); built without it, every function is inline and defined, as before. A function
    shard_of does not name goes by its address."""
    out, open_definition = [], False
    for line in text.splitlines():
        declaration, definition = DECLARATION.fullmatch(line), DEFINITION_LINE.fullmatch(line)
        if line == '#pragma once':
            out += [line] + SHARD_MACRO
        elif declaration:
            out.append(line.replace('inline void', 'ANY360_CPU_E2E_LINKAGE void', 1))
        elif definition:
            name = definition.group(1)
            shard = shard_of[name] if name in shard_of else int(name[4:], 16) // 4 % count
            out += [f'#if ANY360_CPU_E2E_SHARD({shard})', line.replace('inline void', 'ANY360_CPU_E2E_LINKAGE void', 1)]
            open_definition = True
        elif open_definition and line == '}':
            out += [line, '#endif']
            open_definition = False
        else:
            out.append(line)
    return '\n'.join(out) + '\n'


def compared_lines(blocks):
    """with_blocks' blocks with their statements' lines in the header without the marks and the macro's three lines:
    [function, first statement's line, last statement's line, dead]."""
    return [[f, first - len(BLOCK_MACRO) - k, last - len(BLOCK_MACRO) - k - 1, dead]
            for k, (f, first, last, dead) in enumerate(blocks)]


CONSTANT = re.compile(r'compare<u?int(?:32|64)_t>\([^,]+, (-?\d+), ctx\.xer\)|& (0x[0-9A-F]+)ull|& (\d+);'
                      r'|[=<>] (-?\d+)(?:u|ll|ull)?[ )]')


def constant_counts(text):
    """How often the code compares against or masks with each value (compare immediates, rlwinm / andi. masks, trap
    bounds), as 32-bit words; 0, 1 and all ones left out (made-up data has them already)."""
    counts = {}
    for m in CONSTANT.finditer(text):
        value = int(next(g for g in m.groups() if g is not None), 0) & 0xFFFFFFFF
        if value not in (0, 1, 0xFFFFFFFF):
            counts[value] = counts.get(value, 0) + 1
    return counts


TREE_CALL = re.compile(r'\bsub_([0-9A-F]{8})\(')


def tree_facts(order, limit=48):
    """Of each translated function's tree (it and what it calls): the most frequent constants first, and whether the code
    reads the global lock's state. From each body once: the trees themselves together outgrow memory."""
    counts, reads, calls = {}, {}, {}
    for a, body in order:
        text = '\n'.join(body)
        counts[a], reads[a] = constant_counts(text), 'ANY360_CPU_GLOBAL_LOCK_STATE' in text
        calls[a] = {int(c, 16) for c in TREE_CALL.findall(text)}
    facts = {}
    for a, _ in order:
        seen, pending, total = set(), [a], {}
        while pending:
            current = pending.pop()
            if current in seen or current not in calls:
                continue
            seen.add(current)
            pending.extend(calls[current])
            for v, n in counts[current].items():
                total[v] = total.get(v, 0) + n
        facts[a] = ([v for v, _ in sorted(total.items(), key=lambda kv: (-kv[1], kv[0]))][:limit], any(reads[f] for f in seen))
    return facts


def coverage_tables(order, blocks, facts):
    """The stepped table's coverage part: every translated function (roots and callees) with both versions and its
    copy with block marks (cpu_e2e_blocks.h), its blocks (kBlocks: their statements' lines in cpu_e2e_translated.h) and
    the constants its tree compares against (kConstants), from which a test draws states aimed at the blocks the
    pairs' states leave unreached."""
    first, count = {}, {}
    for i, block in enumerate(blocks):
        first.setdefault(block[0], i)
        count[block[0]] = count.get(block[0], 0) + 1
    names = {f'sub_{a:08X}': i for i, (a, _) in enumerate(order)}
    block_rows = ',\n'.join(f'    {{{names[f]}u, {lo}u, {hi}u, {"true" if dead else "false"}}}'
                            for f, lo, hi, dead in blocks)
    rows, values = [], []
    for a, _ in order:
        name = f'sub_{a:08X}'
        found, reads_lock = facts[a]
        free = 'true' if reads_lock else 'false'
        rows.append(f'    {{0x{a:08X}u, {first.get(name, 0)}u, {count.get(name, 0)}u, {len(values)}u, {len(found)}u, '
                    f'ANY360_CPU_TRANSLATED(&translated::e2e::{name}), &reference::cpu_e2e::{name}, '
                    f'ANY360_CPU_TRANSLATED(&translated::e2e_blocks::{name}), {free}}}')
        values += found
    function_rows = ',\n'.join(rows)
    constant_rows = ',\n'.join('    ' + ', '.join(f'0x{v:08X}u' for v in values[i:i + 8])
                               for i in range(0, len(values), 8)) or '    0u'
    return f'''
struct FunctionBlocks {{
  uint32_t address, first_block, blocks, first_constant, constants;
  Function translated, reference, marked;
  bool lock_free;
}};
struct Block {{
  uint32_t function, first_line, last_line;
  bool dead;
}};
inline constexpr FunctionBlocks kFunctions[] = {{
{function_rows}
}};
inline constexpr Block kBlocks[] = {{
{block_rows}
}};
inline constexpr uint32_t kConstants[] = {{
{constant_rows}
}};
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--title', required=True)
    parser.add_argument('--count', type=int, default=300)
    parser.add_argument('--vector', type=int, default=100, help='functions with vector instructions picked beside them')
    parser.add_argument('--min', type=int, default=6)
    parser.add_argument('--aim', type=int, default=16)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--shards', type=int, default=1, help='compile units the functions are spread over')
    args = parser.parse_args()

    pipeline = json.loads((ROOT / 'titles' / args.title / 'pipeline.json').read_text(encoding='utf-8'))
    image = Path(pipeline['image']).read_bytes()
    libraries = ppc_translate.import_libraries(pipeline['xex'])
    table = json.loads((ROOT / 'docs' / 'data' / f'functions-{args.title}.json').read_text(encoding='utf-8'))
    sizes = {int(r[0], 16): int(r[1]) for r in table['rows']}
    found = ppc_model.functions(pipeline['generated'])

    candidates, aimed, older, guest_jumps, takeable = [], {hook: [] for hook in AIMED_HOOKS}, 0, 0, set()
    jumps = sorted(f'{a:08X}' for a in sizes if ppc_translate.find_jump(image, a))
    jump_calls = re.compile(r'\bsub_(%s)\(ctx, base\)' % '|'.join(jumps)) if jumps else None
    patterns = [p for p in (None, OLDER_RECOMPILER, jump_calls) if p is not jump_calls or jump_calls]
    facts = functools.lru_cache(maxsize=None)(lambda address: support_facts(found, address, patterns))
    alone = functools.lru_cache(maxsize=None)(lambda address: translated_alone(image, sizes, address, libraries))
    for address in sorted(sizes):
        if not supported_by_model(facts, f'{address:08X}') or not tree_translates(alone, address):
            continue
        if not supported_by_model(facts, f'{address:08X}', OLDER_RECOMPILER):
            older += 1
            continue
        if jump_calls and not supported_by_model(facts, f'{address:08X}', jump_calls):
            guest_jumps += 1
            continue
        uncovered = {m for m in MNEMONIC.findall(found[f'{address:08X}']) if not ppc_translate.COVERED.fullmatch(m)}
        if uncovered:
            sys.exit(f'cpu_e2e: sub_{address:08X} translates, with instructions not in COVERED_MNEMONICS: '
                     f'{", ".join(sorted(uncovered))}')
        if sizes[address] >= args.min:
            candidates.append(address)
        takeable.add(address)
        for hook, found_in in aimed.items():
            if hook in alone(address)[0] and len(found_in) < args.aim:
                found_in.append(address)
    step = max(1, len(candidates) // args.count)
    roots = candidates[::step][:args.count]
    roots += sorted({a for found_in in aimed.values() for a in found_in} - set(roots))
    bound_list = ROOT / 'titles' / args.title / 'cpu_bind.txt'
    title_bound = []
    if bound_list.exists():
        listed = [int(line.split('#', 1)[0].strip(), 16) for line in bound_list.read_text(encoding='utf-8').splitlines()
                  if line.split('#', 1)[0].strip()]
        title_bound = [a for a in listed if a in takeable and a not in roots]
        for a in listed:
            if a not in takeable:
                print(f'cpu_e2e: sub_{a:08X} of {bound_list.name} left out: not a function both tools take')
        roots += title_bound
    reserving_list = ROOT / 'titles' / args.title / 'cpu_reservation.txt'
    reserving, appended, bind_only = [], [], []
    if reserving_list.exists():
        listed = [int(line.split('#', 1)[0].strip(), 16) for line in reserving_list.read_text(encoding='utf-8').splitlines()
                  if line.split('#', 1)[0].strip()]
        reserving = [a for a in listed if a in takeable]
        appended = [a for a in reserving if a not in roots]
        roots += appended
        # A function left out for a callee's older statements can still be bound: a callee outside the bind list runs
        # the reference's on both sides.
        bind_only = [a for a in listed if a not in takeable and supported_by_model(facts, f'{a:08X}')
                     and tree_translates(alone, a)
                     and supported_by_model(lambda name: facts(name) if name == f'{a:08X}' else (frozenset(), ()),
                                            f'{a:08X}', OLDER_RECOMPILER)]
        print(f'cpu_e2e: {len(reserving)} of the {len(listed)} functions of {reserving_list.name} taken, '
              f'{len(bind_only)} more in the bound set only; left out: '
              + ' '.join(f'{a:08X}' for a in listed if a not in takeable and a not in bind_only))
    picked = set(roots)
    vector_mnemonics = {a: {i.mnemonic for i in ppc_translate.decode_at(image, ppc_translate.discover(image, sizes, a)) if i.mnemonic}
                        for a in candidates if a not in picked}
    with_vector = [a for a in vector_mnemonics if vector_mnemonics[a]]
    extra = []
    for mnemonic in ppc_translate.COVERED_MNEMONICS:
        having = [a for a in with_vector if mnemonic in vector_mnemonics[a] and a not in extra]
        if having and len(extra) < args.vector and not any(mnemonic in vector_mnemonics[a] for a in extra):
            extra.append(having[len(having) // 2])
    rest = [a for a in with_vector if a not in extra]
    step_vector = max(1, len(rest) // max(1, args.vector - len(extra)))
    vector_roots = sorted(extra + rest[::step_vector][:args.vector - len(extra)])
    roots += vector_roots

    done, order = set(), []
    for root in roots:
        ppc_translate.translate_tree(image, sizes, root, done, order, False, libraries)
    bodies = [(f'sub_{a:08X}', body) for a, body in order]
    shard_of = shards(order, args.shards)
    vector = sum(1 for a, _ in order for i in ppc_translate.decode_at(image, ppc_translate.discover(image, sizes, a)) if i.mnemonic)
    args.out.mkdir(parents=True, exist_ok=True)
    what = f'{len(roots)} roots, {len(bodies)} functions'
    for suffix, stepped in (('', True), ('_plain', False)):
        translated = args.out / f'cpu_e2e{suffix}_translated.h'
        reference = args.out / f'cpu_e2e{suffix}_reference.h'
        text = ppc_translate.header(f'{args.title}\'s image', what, f'any360::cpu::translated::e2e{suffix}', bodies)
        text = sharded(with_steps(text) if stepped else text, shard_of, args.shards)
        if stepped:
            marked, blocks = with_blocks(sharded(with_steps(ppc_translate.header(
                f'{args.title}\'s image', what, 'any360::cpu::translated::e2e_blocks', bodies)), shard_of, args.shards))
            (args.out / 'cpu_e2e_blocks.h').write_text(marked, encoding='utf-8')
            blocks = compared_lines(blocks)
        translated.write_text(text, encoding='utf-8')
        subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py'), pipeline['generated'],
                        f'cpu_e2e{suffix}', str(reference)] + [f'{r:08X}' for r in roots + bind_only], check=True,
                       stdout=subprocess.DEVNULL)
        reference_text = reference.read_text(encoding='utf-8')
        reference.write_text(sharded(with_steps(reference_text) if stepped else reference_text, shard_of, args.shards),
                             encoding='utf-8')
        if stepped:
            for needle in (STEP, 'ANY360_CPU_MM_') + FLUSHES:
                counts = [per_function(path.read_text(encoding='utf-8'), needle) for path in (translated, reference)]
                differ = sorted(f for f in counts[0] if counts[0][f] != counts[1].get(f))
                if differ:
                    sys.exit(f'cpu_e2e: {needle} differs between the two versions of {", ".join(differ[:5])}')
        rows = ',\n'.join(f'    {{0x{r:08X}u, {sizes[r]}u, ANY360_CPU_TRANSLATED(&translated::e2e{suffix}::sub_{r:08X}), '
                          f'&reference::cpu_e2e{suffix}::sub_{r:08X}}}' for r in roots)
        coverage = coverage_tables(order, blocks, tree_facts(order)) if stepped else ''
        (args.out / f'cpu_e2e{suffix}_table.h').write_text(f'''// Generated by tools/cpu_e2e.py from {args.title}: the functions both versions take{"" if stepped else ", without steps"}.
#pragma once

#include "cpu_hooks.h"
#include "cpu_indirect.h"

#ifndef ANY360_CPU_TRANSLATED
#define ANY360_CPU_TRANSLATED(f) (f)
#endif

#include "cpu_e2e{suffix}_reference.h"
#include "cpu_e2e{suffix}_translated.h"{chr(10) + '#include "cpu_e2e_blocks.h"' if stepped else ''}

namespace any360::cpu::e2e{suffix} {{

using Function = void (*)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);
struct Pair {{
  uint32_t address, instructions;
  Function translated, reference;
}};
namespace translated = any360::cpu::translated;
namespace reference = any360::xdk::reference;
inline constexpr char kTitle[] = "{args.title}";
inline constexpr unsigned kCandidates = {len(candidates)};
inline constexpr unsigned kOlderRecompiler = {older};
inline constexpr unsigned kVectorInstructions = {vector};
inline constexpr Pair kPairs[] = {{
{rows}
}};
{coverage}
}}  // namespace any360::cpu::e2e{suffix}
''', encoding='utf-8')
    bind_list = set(roots[::2]) | set(reserving) | set(bind_only)
    (args.out / 'cpu_e2e_bind_list.txt').write_text(''.join(f'{r:08X}\n' for r in sorted(bind_list)), encoding='utf-8')
    bound_order = []
    bound_done = set()
    for root in sorted(bind_list):
        ppc_translate.translate_tree(image, sizes, root, bound_done, bound_order, False, libraries, bind_list)
    for suffix, stepped in (('_bind', True), ('_bind_plain', False)):
        reference_suffix = '' if stepped else '_plain'
        bound_bodies = [(f'sub_{a:08X}', [EXTERNAL.sub(
            lambda m: f'::any360::xdk::reference::cpu_e2e{reference_suffix}::sub_{m.group(1)}(ctx, base)', line)
            for line in body]) for a, body in bound_order]
        text = ppc_translate.header(f'{args.title}\'s image', f'{len(bound_bodies)} bound functions',
                                    f'any360::cpu::translated::e2e{suffix}', bound_bodies)
        (args.out / f'cpu_e2e{suffix}_translated.h').write_text(
            sharded(with_steps(text) if stepped else text, shard_of, args.shards), encoding='utf-8')
        rows = ',\n'.join(f'    {{0x{r:08X}u, {sizes[r]}u, &translated::e2e{suffix}::sub_{r:08X}, '
                          f'&reference::cpu_e2e{reference_suffix}::sub_{r:08X}}}' for r in sorted(bind_list))
        (args.out / f'cpu_e2e{suffix}_table.h').write_text(f"""// Generated by tools/cpu_e2e.py from {args.title}: a bind list of every other function of the e2e set, each
// bound to its translation, its calls to functions outside the list going to the reference's (the title's own){"" if stepped else ", without steps"}.
#pragma once

#include "cpu_hooks.h"
#include "cpu_indirect.h"

#include "cpu_e2e{reference_suffix}_reference.h"
#include "cpu_e2e{suffix}_translated.h"

namespace any360::cpu::e2e{suffix} {{

using Function = void (*)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);
struct Pair {{
  uint32_t address, instructions;
  Function translated, reference;
}};
namespace translated = any360::cpu::translated;
namespace reference = any360::xdk::reference;
inline constexpr char kTitle[] = "{args.title}";
inline constexpr Pair kPairs[] = {{
{rows}
}};

}}  // namespace any360::cpu::e2e{suffix}
""", encoding='utf-8')
    print(f'cpu_e2e: {args.title}: {len(candidates)} functions both tools take ({older} more left out: their '
          f'recompilation comes from an older recompiler; {guest_jumps}: it runs setjmp / longjmp as guest code), '
          f'{len(roots)} picked '
          f'({len(roots) - min(args.count, len(candidates[::step])) - len(vector_roots) - len(title_bound) - len(appended)} for the runtime hooks: '
          f'{", ".join(f"{h[11:].lower()} {len(a)}" for h, a in aimed.items())}; {len(vector_roots)} of the '
          f'{len(with_vector)} others with vector instructions; {len(title_bound)} the title binds, {len(appended)} more that reserve), '
          f'{len(bodies)} translated with their callees')


if __name__ == '__main__':
    main()
