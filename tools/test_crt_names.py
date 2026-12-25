#!/usr/bin/env python3
"""titles/<title>/crt_names.json: the names of the title's C runtime functions.

    python -I tools/test_crt_names.py

Each file: {"0x82AB5268": [name, what it was read from], ...} and a "_comment"; an address once, with the
seed's name when the seed has it too; a function of the title's recompiled code (when it is on this machine); and, in a title whose bench counts the
error reports (tools/crt_reference_models.py, REPORTED), the functions that make them.
"""
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import crt_reference_models as models
import inventory

ROOT = Path(__file__).resolve().parent.parent
TITLES = ROOT / 'titles'


def shape(text):
    """({address: name}, what is wrong with the file's form)."""
    wrong, names = [], {}
    pairs = json.loads(text, object_pairs_hook=lambda p: p)
    if not isinstance(pairs, list) or not all(isinstance(p, tuple) for p in pairs):
        return {}, ['not an object']
    for key, value in pairs:
        if key == '_comment':
            continue
        if not re.fullmatch(r'0x[0-9A-F]{7}[048C]', key):
            wrong.append(f'{key}: not the address of a function (0x and 8 upper-case digits, a multiple of 4)')
        elif key in names:
            wrong.append(f'{key}: twice')
        elif not (isinstance(value, list) and len(value) == 2 and all(isinstance(v, str) and v.strip() for v in value)):
            wrong.append(f'{key}: not [name, what it was read from]')
        else:
            names[key] = value[0]
    return names, wrong


def two_names(names, seeded):
    return [f'{a} {names[a]}: db/xdk_seed.json names it {seeded[a]}' for a in names if seeded.get(a, names[a]) != names[a]]


def bench_lacks(title, names):
    """The error report functions the title's bench stands in for and the file does not name."""
    listed = models.FUNCTIONS + models.CRACKDOWN_MORE if title == 'crackdown' else models.TITLE_FUNCTIONS.get(title, [])
    if title in models.TITLE_STUBS or not models.REPORTED & {key for key, *_ in listed}:
        return []
    return [f'{n}: the bench needs its address' for n in sorted(models.STUBBED - set(names.values()))]


def functions(title):
    """The addresses of the title's recompiled functions, or None when its generated code is not on this machine."""
    config = next(p for p in (TITLES / title / f for f in ('pipeline.json', 'progress.json')) if p.exists())
    folders = inventory.generated_dirs(json.loads(config.read_text(encoding='utf-8')).get('generated'))
    lists = [sorted(f.glob('*_init.cpp')) for f in folders]
    if not lists or not all(lists):
        return None
    return {'0x' + a.upper() for files in lists for p in files
            for a in re.findall(r'\{ 0x([0-9A-Fa-f]{8}), \w+ \}', p.read_text(encoding='utf-8', errors='replace'))}


def seeded_in(title):
    seed = json.loads((ROOT / 'db' / 'xdk_seed.json').read_text(encoding='utf-8'))['functions']
    return {e['titles'][title]: e['name'] for e in seed if title in e.get('titles', {})}


def test_rules():
    good = '{"_comment": "c", "0x82000010": ["_errno", "read"], "0x82000020": ["_errno", "a second copy"]}'
    assert shape(good) == ({'0x82000010': '_errno', '0x82000020': '_errno'}, [])
    for bad, said in (('{"0x82000010": ["a", "b"], "0x82000010": ["c", "d"]}', 'twice'), ('{"0x82000012": ["a", "b"]}', 'address'),
                      ('{"82000010": ["a", "b"]}', 'address'), ('{"0x8200001c": ["a", "b"]}', 'address'),
                      ('{"0x82000010": "a"}', 'not [name'), ('{"0x82000010": ["", "b"]}', 'not [name'), ('["a"]', 'not an object')):
        assert said in ''.join(shape(bad)[1]), bad
    assert two_names({'0x82000010': 'a'}, {'0x82000010': 'b'})
    assert not two_names({'0x82000010': 'a'}, {'0x82000010': 'a', '0x82000020': 'b'})
    assert [x.split(':')[0] for x in bench_lacks('crackdown', {'0x82000010': '_errno'})] == ['_invalid_parameter']
    assert not bench_lacks('tdu', {})


def main():
    test_rules()
    failures, unread = 0, []
    paths = sorted(TITLES.glob('*/crt_names.json'))
    assert paths
    for path in paths:
        title = path.parent.name
        names, wrong = shape(path.read_text(encoding='utf-8'))
        wrong += two_names(names, seeded_in(title)) + bench_lacks(title, names)
        there = functions(title)
        if there is None:
            unread.append(title)
        else:
            wrong += [f'{a} {names[a]}: no function of the title starts there' for a in names if a not in there]
        for w in wrong:
            print(f'{title}: {w}')
        failures += len(wrong)
    print(f'crt_names: {len(paths)} titles, {failures} wrong' +
          (f"; addresses not checked, no generated code here: {', '.join(unread)}" if unread else ''))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
