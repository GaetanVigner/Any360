#!/usr/bin/env python3
"""Engines and middleware of the titles: db/engines.json and docs/ENGINES.md.

Which engine and which middleware each title uses, with their versions on the console and on PC, and the names found
for functions of the title. A name says what a function is, not that Any360 has it: nothing here counts as native
(that is db/natives.json and db/libs). Two states:
- "identified": the name is read in the title's own Xbox code (a table of names and addresses, a string it prints);
- "hypothesis": matched with the PC version by shape, order or virtual table. To be proven on the Xbox code before use.
A method written Class::vfN is entry N of the class's virtual table; its real name is not known.

  python -I tools/engines.py                  docs/ENGINES.md from db/engines.json
  python -I tools/engines.py --import <rows>  the rows of a matching session replace those of the libraries it has
"""
import argparse
import json
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / 'db' / 'engines.json'
PAGE = ROOT / 'docs' / 'ENGINES.md'
STATES = ('identified', 'hypothesis')
KINDS = ('engine', 'middleware', 'library')
COMMENT = ('Engines and middleware by title, and names found for title functions. A name is not a native function. '
           'States and rules: tools/engines.py.')


def merge(data, rows):
    """`data` with the libraries of `rows` ({libraries, functions} as a matching session writes them) replaced."""
    names = {lib['library'] for lib in rows['libraries']}
    libraries = {lib['library']: lib for lib in data.get('libraries', []) if lib['library'] not in names}
    for lib in rows['libraries']:
        titles = {title: {key: value for key, value in (('xbox', at.get('xbox_version')), ('pc', at.get('pc_version'))) if value}
                  for title, at in sorted(lib['titles'].items())}
        libraries[lib['library']] = {'library': lib['library'], 'kind': lib['kind'], 'titles': titles}
    functions = {}
    for row in [f for f in data.get('functions', []) if f['library'] not in names] + rows['functions']:
        state = row.get('state') or ('identified' if row['status'].startswith('v') else 'hypothesis')
        entry = functions.setdefault((row['library'], row['name'], state), {
            'library': row['library'], 'name': row['name'], 'state': state, 'titles': defaultdict(set), 'db_ids': set()})
        for title, addresses in row['titles'].items():
            entry['titles'][title].update(addresses)
        entry['db_ids'].update(row.get('db_ids') or ([row['db_id']] if row.get('db_id') else []))
    out = []
    for key in sorted(functions):
        entry = functions[key]
        row = {'library': entry['library'], 'name': entry['name'], 'state': entry['state'],
               'titles': {title: sorted(at) for title, at in sorted(entry['titles'].items())}}
        if entry['db_ids']:
            row['db_ids'] = sorted(entry['db_ids'])
        out.append(row)
    return {'_comment': COMMENT, 'libraries': [libraries[name] for name in sorted(libraries)], 'functions': out}


def problems(data, ids, titles):
    """What is wrong in the data: unknown titles, states or db/libs ids, an address with two names."""
    out, at = [], {}
    libraries = {lib['library']: lib for lib in data['libraries']}
    for lib in data['libraries']:
        if lib['kind'] not in KINDS:
            out.append(f"{lib['library']}: kind {lib['kind']}")
        out += [f"{lib['library']}: unknown title {title}" for title in lib['titles'] if title not in titles]
    for row in data['functions']:
        if row['library'] not in libraries:
            out.append(f"{row['name']}: unknown library {row['library']}")
        if row['state'] not in STATES:
            out.append(f"{row['name']}: state {row['state']}")
        out += [f"{row['name']}: no {i} in db/libs" for i in row.get('db_ids', []) if i not in ids]
        for title, addresses in row['titles'].items():
            if title not in titles:
                out.append(f"{row['name']}: unknown title {title}")
            for address in addresses:
                if at.setdefault((title, address), row['name']) != row['name']:
                    out.append(f"{title} {address}: {row['name']} and {at[title, address]}")
    return out


def library_ids():
    ids = set()
    for path in (ROOT / 'db' / 'libs').glob('*.json'):
        entries = json.loads(path.read_text(encoding='utf-8'))
        for entry in entries.get('functions') or entries.get('entries') or []:
            ids.add(entry['id'])
    return ids


def dump(data):
    """One row a line, so that a change shows as the rows it touches."""
    parts = [f'  "_comment": {json.dumps(data["_comment"])}']
    for key in ('libraries', 'functions'):
        parts.append(f'  "{key}": [\n' + ',\n'.join('    ' + json.dumps(row, ensure_ascii=False) for row in data[key]) + '\n  ]')
    return '{\n' + ',\n'.join(parts) + '\n}\n'


def page(data):
    counts = Counter((row['library'], row['state']) for row in data['functions'])
    lines = ['# Engines and middleware of the titles', '',
             'Generated by `tools/engines.py` from `db/engines.json`; do not edit.', '',
             'What each title is built on, and how many of its functions have a name. A name says what a function is, not '
             'that Any360 has a native version of it. *Identified*: read in the title\'s own Xbox code. *Hypothesis*: '
             'matched with the PC version of the game, to be proven on the Xbox code before use.', '',
             '| Library | Kind | Titles (console version / PC version) | Identified | Hypothesis |', '|---|---|---|---|---|']
    for lib in sorted(data['libraries'], key=lambda lib: (KINDS.index(lib['kind']), lib['library'].lower())):
        titles = '; '.join(title + (f" ({at.get('xbox', '?')} / {at.get('pc', '?')})" if at else '')
                           for title, at in lib['titles'].items())
        lines.append(f"| {lib['library']} | {lib['kind']} | {titles} | {counts[lib['library'], 'identified']} "
                     f"| {counts[lib['library'], 'hypothesis']} |")
    return '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--import', dest='rows')
    args = parser.parse_args()
    data = json.loads(DATA.read_text(encoding='utf-8')) if DATA.exists() else {}
    if args.rows:
        data = merge(data, json.loads(Path(args.rows).read_text(encoding='utf-8')))
        DATA.write_text(dump(data), encoding='utf-8', newline='\n')
    PAGE.write_text(page(data), encoding='utf-8', newline='\n')
    states = Counter(row['state'] for row in data['functions'])
    print(f"{len(data['libraries'])} libraries, {states['identified']} functions identified, {states['hypothesis']} hypotheses")


if __name__ == '__main__':
    main()
