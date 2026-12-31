#!/usr/bin/env python3
"""The CPU instruction ids Any360 translates, tests and has benched: the "translated" state of db/instructions.json
(tools/build_db.py). An id is in it when all of these hold:

- a word of a case of layer/cpu/tests/isa_cases.txt that cpu_isa_tests checks is named by that id, as the reference's
  recompiler names it (tools/ppc_encodings.py); or a word of cpu_instruction_tests (tools/instruction_bench.py) that
  the test compares with a reference written from a manual (vmx_integer_reference.h, the vector loads and stores, and
  the words ReXGlue has no form of, which the test refuses without a reference);
- a table of cpu_instruction_bench archived in docs/perf/archive (cpu_instruction_bench*.txt) has its row: the older
  instruction benchmarks measured statements that gave ReXGlue's results where the console's are others; or a table of
  cpu_flow_bench archived there (cpu_flow_bench*.txt) has a row of its own name with Any360's time: such a row counts
  for that instruction alone, neither for the one it is a form of nor for its forms;
- an id that is another's words under an old or a shorter name (tools/xenon_isa.py, `form`) has what its instruction has
  (a cpu_flow_bench row excepted), once sampled words of it are ones the translator takes;
- layer/cpu/tests/isa_differences.json lists it neither under "differs" (the translation does not give the console's
  result) nor under "unknown" (no document at hand settles the console's result for some operands).

  python -I tools/cpu_tested.py --sdk <the reference SDK's sources>   (the counts, and what each used id lacks)
"""
import argparse
import json
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import coverage  # noqa: E402
import instruction_bench  # noqa: E402
import ppc_encodings  # noqa: E402
import xenon_isa  # noqa: E402
from ppc.common import Unsupported  # noqa: E402
from ppc.instruction import Instruction, illegal  # noqa: E402

TESTS = ROOT / 'layer' / 'cpu' / 'tests'
BENCHES = ROOT / 'docs' / 'perf' / 'archive'
BENCH_ROW = re.compile(r'^ {2}([a-z][a-z0-9_.]*) \([a-z, ]+\) +\| +(?:-|[\d.]+(?: \(-?[\d.]+\))?) \|', re.M)
FLOW_ROW = re.compile(r'^ {2}([a-z][a-z0-9_.]*[+-]?)(?: \([^)|\n]*\))? +'
                      r'(?:-|never taken|always taken|random|not taken|case 0|random case) +\| +-?[\d.]+ \| +'
                      r'(?:-|-?[\d.]+ \(-?[\d.]+\)) \| +-?[\d.]+ \(', re.M)
VECTOR_MEMORY = re.compile(r'(?:lv|stv)(?:e[bhw]x|xl?|[lr]xl?)(?:128)?')
DIRECTIVES = ('import', 'setjmp', 'longjmp')


def case_words(cases, checked):
    """The words of the cases that `checked` (cpu_isa_tests.cpp's text) runs."""
    words = set()
    for line in cases.splitlines():
        name, *rest = line.split('#', 1)[0].split() or ['']
        if name and name[0] != '@' and name not in DIRECTIVES and f'&isa::{name})' in checked:
            words.update(int(w, 16) for w in rest)
    return words


def referenced_words(rows, reference):
    """The words of instruction_bench's rows that cpu_instruction_tests compares with a manual's rule: `reference`,
    vmx_integer_reference.h's text."""
    names = set(re.findall(r'^ +\{"(v[a-z0-9]+)"', reference, re.M))
    return {word for mnemonic, word, _, forms in rows
            if not forms['rexglue'] or re.sub(r'(128)?\.?$', '', mnemonic) in names or VECTOR_MEMORY.fullmatch(mnemonic)}


def differences(text, ids):
    """({mnemonic}, {mnemonic}) of isa_differences.json's "differs" and "unknown", the record forms with the others."""
    table = json.loads(text)
    listed = {row_name for part in ('expected', 'differs', 'unknown') for row in table[part] for row_name in row['ids']}
    stray = sorted(m for m in listed if m not in ids)
    if stray:
        raise SystemExit(f'cpu_tested: isa_differences.json names no instruction: {", ".join(stray)}')
    return tuple({form for row in table[part] for m in row['ids'] for form in (m, f'{m}.') if form in ids}
                 for part in ('differs', 'unknown'))


def decodes(row):
    """Whether the translator takes the row's sampled words."""
    words = xenon_isa.samples(row)
    try:
        return bool(words) and all(not illegal(w) and Instruction(0x82000000, w).code for w in words)
    except Unsupported:
        return False


def bench_rows(folder, pattern, row, ids):
    """The ids of the rows `row` finds in the archived outputs named `pattern`."""
    return {ids[m] for path in folder.glob(f'*/{pattern}')
            for m in row.findall(path.read_text(encoding='utf-8', errors='replace')) if m in ids}


def has_bench(ident, form, instruction_rows, flow_rows):
    """Whether ident has a time: its instruction's row of cpu_instruction_bench, or its own of cpu_flow_bench."""
    return form.get(ident, ident) in instruction_rows or ident in flow_rows


def lacks(sdk):
    """{id: what keeps it out of the state}, a tuple of 'test', 'bench', 'difference' and 'document'; () for an id in it."""
    ids, _ = coverage.sdk_instructions(sdk)
    rows, processor = ppc_encodings.load(sdk), ppc_encodings.dialect(sdk)
    words = case_words((TESTS / 'isa_cases.txt').read_text(encoding='utf-8'),
                       (TESTS / 'cpu_isa_tests.cpp').read_text(encoding='utf-8'))
    words |= referenced_words(instruction_bench.rows(), (TESTS / 'vmx_integer_reference.h').read_text(encoding='utf-8'))
    named = (ppc_encodings.find(rows, w, processor) for w in words)
    tested = {row.id for row in named if row}
    benched = bench_rows(BENCHES, 'cpu_instruction_bench*.txt', BENCH_ROW, ids)
    flow = bench_rows(BENCHES, 'cpu_flow_bench*.txt', FLOW_ROW, ids)
    differ, unknown = ({ids[m] for m in names} for names in differences(
        (TESTS / 'isa_differences.json').read_text(encoding='utf-8'), ids))
    answers, first = xenon_isa.load(sdk), {}
    for row in rows:
        first.setdefault(row.id, row)
    form = {i: xenon_isa.root(answers, i) for i in set(ids.values())
            if answers[i]['answer'] == 'form' and i not in tested and decodes(first[i])}
    return {i: tuple(what for what, missing in (('test', form.get(i, i) not in tested),
                                                ('bench', not has_bench(i, form, benched, flow)),
                                                ('difference', form.get(i, i) in differ),
                                                ('document', form.get(i, i) in unknown)) if missing)
            for i in set(ids.values())}


def state_of(missing):
    """The database state of an id that lacks `missing`: "translated"; "translated_unknown" when the only thing lacking is
    a documented case (the manuals leave one of its results undefined); None for one that still needs work."""
    return 'translated' if not missing else 'translated_unknown' if missing == ('document',) else None


def states(sdk):
    """{id: its state}, for the ids that have one."""
    return {i: state_of(missing) for i, missing in lacks(sdk).items() if state_of(missing)}


def translated(sdk):
    """The ids in the state."""
    return {i for i, state in states(sdk).items() if state == 'translated'}


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--sdk', type=Path, required=True)
    args = parser.parse_args()
    missing = lacks(args.sdk)
    rows = json.loads((ROOT / 'db' / 'instructions.json').read_text(encoding='utf-8'))
    used = [r for r in rows if r['titles']]
    print(f'cpu_tested: {sum(1 for m in missing.values() if not m)} ids translated, tested and benched, '
          f'{sum(1 for r in used if not missing[r["id"]])} of the {len(used)} used by a known title')
    for what, count in Counter(missing[r['id']] for r in used).most_common():
        names = [r['mnemonic'] for r in used if missing[r['id']] == what]
        print(f'  {count:4d} used, lacking {" + ".join(what) or "nothing"}: {" ".join(names)}')


if __name__ == '__main__':
    main()
