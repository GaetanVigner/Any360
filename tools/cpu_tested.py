#!/usr/bin/env python3
"""The CPU instruction ids Any360 translates, tests and has benched: the "translated" state of db/instructions.json
(tools/build_db.py). An id is in it when all of these hold:

- a word of a case of layer/cpu/tests/isa_cases.txt that cpu_isa_tests checks is named by that id, as the reference's
  recompiler names it (tools/ppc_encodings.py);
- a table of an instruction benchmark archived in docs/perf/archive (cpu_*_bench*.txt) has its row;
- layer/cpu/tests/isa_differences.txt does not list it.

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
import ppc_encodings  # noqa: E402

TESTS = ROOT / 'layer' / 'cpu' / 'tests'
BENCHES = ROOT / 'docs' / 'perf' / 'archive'
BENCH_ROW = re.compile(r'^ {2}([a-z][a-z0-9_.]*) \([a-z, ]+\) +\| +[\d.]+ \|', re.M)
DIRECTIVES = ('import', 'setjmp', 'longjmp')


def case_words(cases, checked):
    """The words of the cases that `checked` (cpu_isa_tests.cpp's text) runs."""
    words = set()
    for line in cases.splitlines():
        name, *rest = line.split('#', 1)[0].split() or ['']
        if name and name[0] != '@' and name not in DIRECTIVES and f'&isa::{name})' in checked:
            words.update(int(w, 16) for w in rest)
    return words


def differences(text):
    """{mnemonic: difference} of isa_differences.txt."""
    out = {}
    for line in text.splitlines():
        if line.strip() and not line.startswith('#'):
            names, _, reason = line.partition(':')
            out.update((name, reason.strip()) for name in names.split())
    return out


def lacks(sdk):
    """{id: what keeps it out of the state}, a tuple of 'test', 'bench' and 'difference'; () for an id in it."""
    ids, _ = coverage.sdk_instructions(sdk)
    rows, processor = ppc_encodings.load(sdk), ppc_encodings.dialect(sdk)
    named = (ppc_encodings.find(rows, w, processor) for w in case_words(
        (TESTS / 'isa_cases.txt').read_text(encoding='utf-8'), (TESTS / 'cpu_isa_tests.cpp').read_text(encoding='utf-8')))
    tested = {row.id for row in named if row}
    benched = {ids[m] for path in BENCHES.glob('*/cpu_*_bench*.txt')
               for m in BENCH_ROW.findall(path.read_text(encoding='utf-8', errors='replace')) if m in ids}
    differ = differences((TESTS / 'isa_differences.txt').read_text(encoding='utf-8'))
    unknown = sorted(m for m in differ if m not in ids)
    if unknown:
        raise SystemExit(f'cpu_tested: isa_differences.txt names no instruction: {", ".join(unknown)}')
    differ = {ids[m] for m in differ}
    return {i: tuple(what for what, missing in (('test', i not in tested), ('bench', i not in benched),
                                                ('difference', i in differ)) if missing)
            for i in set(ids.values())}


def translated(sdk):
    """The ids in the state."""
    return {i for i, missing in lacks(sdk).items() if not missing}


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
