#!/usr/bin/env python3
"""What each system call's implementation rests on: db/system_call_proofs/<family>.json, one file a family.

  {"NtExample": {"contract": "known", "source": "where the answer comes from",
                 "unit": ["sys_example_tests"],
                 "game": [{"title": "crackdown", "version": "0.1.1580"}]},
   "XamExample": {"contract": "uncertain", "unknown": "what no source says", "unit": ["sys_example_tests"]}}

`contract` is "known" when a source (the console's documentation, a title's code) gives the inputs, outputs and statuses,
"uncertain" when a part of them is a guess. `unit` names the tests that check the call's inputs and outputs, `game` the
titles whose running code called it with the right results. proof() gives one of:

  game        contract known, checked in a game
  unit        contract known, checked by unit tests only
  uncertain   the contract is a guess, whatever tests it: never counted as proven
  unrecorded  nothing recorded yet (the calls written before this file existed)

Standard library only, Python 3.8.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FOLDER = ROOT / 'db' / 'system_call_proofs'
STATES = ('game', 'unit', 'uncertain', 'unrecorded')
FIELDS = {'contract', 'source', 'unknown', 'unit', 'game', 'note'}
VERSION = re.compile(r'0\.1\.\d+')


def load(folder=FOLDER):
    """{call: row} of every family; a call in two files is an error."""
    rows = {}
    for path in sorted(Path(folder).glob('*.json')):
        for name, row in json.loads(path.read_text(encoding='utf-8')).items():
            if name in rows:
                raise ValueError(f'{path.name}: {name} is already in another family')
            rows[name] = row
    return rows


def proof(row):
    if not row:
        return 'unrecorded'
    if row['contract'] == 'uncertain':
        return 'uncertain'
    return 'game' if row.get('game') else 'unit'


def problems(rows, exports, tests, titles):
    """What is wrong in `rows`. `exports`: the calls Any360 provides; `tests`: {test: its source}; `titles`: the known ones."""
    out = []
    for name, row in rows.items():
        def bad(why):
            out.append(f'{name}: {why}')
        if name not in exports:
            bad('not a call Any360 provides')
        if set(row) - FIELDS:
            bad(f'unknown fields {sorted(set(row) - FIELDS)}')
        contract = row.get('contract')
        if contract not in ('known', 'uncertain'):
            bad('contract is "known" or "uncertain"')
        if contract == 'known' and not row.get('source', '').strip():
            bad('a known contract names its source')
        if contract == 'uncertain' and not row.get('unknown', '').strip():
            bad('an uncertain contract says what is unknown')
        if not row.get('unit') and not row.get('game'):
            bad('neither a unit test nor a game')
        for test in row.get('unit', []):
            if test not in tests:
                bad(f'no test named {test}')
            elif not re.search(rf'\b{re.escape(name)}\b', tests[test]):
                bad(f'{test} does not name it')
        for seen in row.get('game', []):
            if seen.get('title') not in titles:
                bad(f'no title {seen.get("title")}')
            if not VERSION.fullmatch(seen.get('version', '')):
                bad('a game check gives its Any360 version')
    return out


def sources():
    """{test: source} of the tests of layer/sys: the executable's name is its source's."""
    return {p.stem: p.read_text(encoding='utf-8', errors='replace') for p in (ROOT / 'layer' / 'sys' / 'tests').glob('*_tests.cpp')}


def main():
    calls = json.loads((ROOT / 'db' / 'system_calls.json').read_text(encoding='utf-8'))
    exports = {c['name'] for c in calls if c['kind'] != 'message' and c['any360'] in ('native', 'uncertain')}
    rows = load()
    wrong = problems(rows, exports, sources(), {p.name for p in (ROOT / 'titles').iterdir()})
    print('\n'.join(wrong + [f'system_call_proofs: {len(rows)} calls recorded, {len(wrong)} problems']))
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
