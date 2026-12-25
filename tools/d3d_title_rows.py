#!/usr/bin/env python3
"""A title's rows of layer/host/rexglue/tests/d3d_title_rows.json (which function of the title host_d3d_limit_bench_<title>
holds each native against), from what its port binds.

Each D3dState binding of the port's sources whose native a row of d3d_limit_rows.inc times, and each binding of a native of
d3d_call_rows.inc (CALLS), is a candidate. It is written when the title's function is certain to be the row's:
  same     tools/d3d_setter_check.py ran it and Crackdown's on the same devices and both did the same, no offset it
           touches outside the title's layout
  copy     the check could not follow it, and titles/<title>/d3d_names.json has it with the same instructions as Crackdown's
The others are printed with the reason and get no row. The title's addresses already in the file stay.

  python -I tools/d3d_title_rows.py <title> <port source folder> [--write]
Standard library only, Python 3.8.
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_setter_check as setter_check  # noqa: E402
import d3d_unread_binds as unread_binds  # noqa: E402

TESTS = ROOT / 'layer/host/rexglue/tests'
FILE = TESTS / 'd3d_title_rows.json'
ROW = re.compile(r'^\s*ROW\("[^"]*",\s*([0-9A-F]{8}),\s*\((.*?)\),\s*\(cs::', re.M)
# The native of each function of d3d_call_rows.inc.
CALLS = {'ResourceAddRefOrOriginal': '826ACC90', 'ResourceReleaseOrOriginal': '826ACD08', 'VertexBufferUnlock': '826ACE90',
         'FlushCpuRange': '826C4C70', 'FlushFetchConstantsOrOriginal': '826C5D40', 'FlushWaitGroupOrOriginal': '826C5BC0',
         'DrawVerticesUp': '826B9688', 'Reserve': '00000001', 'GpuBeginShaderConstantF4': '00000002',
         'ResourceUnlockOrOriginal': '826ACB80', 'WindowScissorPacketsOrOriginal': '826AF370',
         'ResourceLockOrOriginal': '826AC8F0', 'VertexBufferLockOrOriginal': '826ACE40',
         'KickOrOriginal': '826BB408', 'BlockUntilIdleOrOriginal': '00000003',
         'RingSubmitOrOriginal': '826BAD58'}
SAME_CODE = "the same instructions as crackdown's"


def kind(text):
    """A binding's or a row's native, its namespaces and D3dState<> left out. The level bytes' two forms are one row
    (d3d_reference_models.level_forms)."""
    text = re.sub(r'\w*::|\s', '', text)
    m = re.fullmatch(r'D3dState<(.*)>', text)
    return re.sub(r'^TextureLevelBytes32$', 'TextureLevelBytes', m.group(1) if m else text)


def candidates(texts, rows):
    """({address: [Crackdown's of the same native]}, the same of the calls, {address: native without a row})."""
    of = {}
    for m in ROW.finditer(rows):
        of.setdefault(kind(m.group(2)), []).append(m.group(1))
    setters, calls, without = {}, {}, {}
    for text in texts:
        for _, address, bound in unread_binds.natives_bound(text):
            native = kind(bound.split(',')[0] if '<' not in bound else bound)
            if native in CALLS:
                calls[address] = [CALLS[native]]
            elif native in of:
                setters[address] = of[native]
            elif 'D3dState' in bound:
                without[address] = native
    return setters, calls, without


def certain(address, crackdown, verdict, evidence):
    """The reason a candidate gets its row, or None. `verdict`: d3d_setter_check.compare's."""
    if verdict[0] == 'same' and not verdict[2]:
        return 'same'
    if verdict[0] == 'undecided' and evidence == SAME_CODE:
        return 'copy'
    return None


def write(data):
    """The file's text."""
    def blocks(section, line):
        items = list(section.items())
        return ',\n'.join(line(t, v) for t, v in items) + '\n'

    def lines(values, per):
        return ',\n'.join('   ' + ', '.join(values[i:i + per]) for i in range(0, len(values), per))

    def title(name, rows):
        return '  "%s": {\n%s\n  }' % (name, lines(['"%s": "%s"' % r for r in rows.items()], 4))
    return ('{\n "_comment": %s,\n "titles": {\n%s },\n "calls": {\n%s },\n "calls_unread": {\n%s },\n "title_code": {\n%s }\n}\n' % (
        json.dumps(data['_comment']), blocks(data['titles'], title),
        blocks(data['calls'], lambda t, v: '  "%s": %s' % (t, json.dumps(v))),
        blocks(data['calls_unread'], lambda t, v: '  "%s": %s' % (t, json.dumps(v))),
        blocks(data['title_code'], lambda t, v: '  "%s": [\n%s\n  ]' % (t, lines(['"%s"' % a for a in v], 8)))))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('title')
    ap.add_argument('folder', type=Path)
    ap.add_argument('--write', action='store_true')
    args = ap.parse_args()
    texts = [p.read_text(encoding='utf-8', errors='replace') for p in sorted(args.folder.rglob('*'))
             if p.suffix in ('.cpp', '.h', '.inc')]
    setters, calls, without = candidates(texts, (TESTS / 'd3d_limit_rows.inc').read_text(encoding='utf-8'))
    names = ROOT / 'titles' / args.title / 'd3d_names.json'
    names = json.loads(names.read_text(encoding='utf-8')) if names.exists() else {}
    data = json.loads(FILE.read_text(encoding='utf-8'))
    title, reference = setter_check.side(args.title), setter_check.side('crackdown', setter_check.lm.layout_defaults())
    for section, found in (('titles', setters), ('calls', calls)):
        rows = dict(data[section].get(args.title, {}))
        for address, choices in sorted(found.items()):
            if address in rows or section == 'calls' and address in data['calls_unread'].get(args.title, {}):
                continue
            evidence, said = (names.get('0x' + address) or ['', '', ''])[-1], []
            for crackdown in choices:
                if 'sub_' + address not in title.bodies or 'sub_' + crackdown not in reference.bodies:
                    said.append(f'{crackdown}: no code to compare')
                    continue
                verdict = setter_check.compare(title, 'sub_' + address, reference, 'sub_' + crackdown)
                why = certain(address, crackdown, verdict, evidence)
                if why:
                    rows[address] = crackdown
                    print(f'{address} -> {crackdown}: {why}')
                    break
                said.append(f'{crackdown}: {verdict[0]} ({verdict[1]})' + (f', unread {verdict[2]}' if verdict[2] else ''))
            else:
                print(f'{address}: NO ROW, ' + '; '.join(said) + f'; names: {evidence or "none"}')
        if rows:
            data[section][args.title] = dict(sorted(rows.items()))
            data[section] = dict(sorted(data[section].items()))
    for address, native in sorted(without.items()):
        print(f'{address}: no row times {native}')
    if args.write:
        FILE.write_bytes(write(data).encode('utf-8'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
