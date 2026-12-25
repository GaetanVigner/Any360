#!/usr/bin/env python3
"""What a port binds of Any360's natives: the first step after a title's decompilation (docs/PIPELINE.md).

The title's library functions, as tools/native_recognise.py finds them in its recompiled code (or from its --json report)
and as db/xdk.json already places them, against the catalogue (db/natives.json). Three lists, in <out>:
  bind_now.inc       proven in the titles each line names. A proof in one title proves nothing in another: unless the line
                     says "proven here", it is still to prove on this title's own code (docs/PIPELINE.md, "Recording a
                     proof")
  work_branch.inc    proven nowhere on the code as it is: bind on the work branch, then prove
  not_to_bind.txt    the others, and why: wrong or slower in this title, the title's code kept, not found for sure
A native whose code names a field the title's layout lacks says so: it may decline every call, silently.
A line whose values are the title's own (<...>) is written as a comment, with where they come from; a function that a
generator binds in the title's build has its CMake call instead of a line, as both would define it.

    python -I tools/native_port.py <title> --out <folder> [--report <native_recognise.json>] [--compare]
--compare: also what the port's sources bind today that the lists do not, and the reverse.
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import d3d_layout_header
import native_recognise

ROOT = Path(__file__).resolve().parent.parent
NATIVES = ROOT / 'db' / 'natives.json'
HEADS = {'bind_now': 'Bind now: proven in the titles named, still to prove here unless a line says "proven here".',
         'work_branch': 'Bind on the work branch: proven in no title on the code as it is, to prove here.'}
RULE = 'A proof in one title proves nothing in another: each bind is proven on this title\'s own code.'
WHY = {'ambiguous': 'several functions of the title have its instructions', 'weak': 'too short to be told from another function',
       'shared': 'another native has the same address', 'differs': 'the same instructions with other numbers: another build',
       'similar': 'only a similar body: another build', 'none': 'not found', 'recognised': 'recognised'}


def place(native, title, report):
    """(address, how) of a native in the title; address None when it is not known for sure."""
    known = native['known_in'].get(title)
    r = report.get(native['native'])
    found = r['address'] if r and r['state'] == 'recognised' else None
    if known and found and known.upper() != found.upper():
        return None, f'db/xdk.json has it at {known}, the recogniser at {found}'
    if known:
        return known, 'db/xdk.json' + (' and the recogniser' if found else '')
    if found:
        return found, f"the recogniser ({r['level']})"
    if r is None:
        return None, 'no title it could be recognised from'
    where = ', '.join(r.get('addresses', []) or [s[1] for s in r.get('similar', [])][:1])
    return None, WHY[r['state']] + (f' ({where})' if where else '')


def copies(native, title, named, first):
    """The other addresses of a native in the title: [(address, how)], from db/libs and the proofs already made there."""
    out = {a.upper().replace('0X', '0x'): 'db/libs, another copy' for a in named.get(native['native'], [])}
    out.update({p['address']: 'its proof, another copy' for p in native.get('proofs', []) if p['title'] == title})
    return [(a, how) for a, how in sorted(out.items()) if not first or int(a, 16) != int(first, 16)]


def names_in(title):
    """{native name: [address]} the library inventory (db/libs) gives in the title."""
    out = {}
    for path in sorted((ROOT / 'db' / 'libs').glob('*.json')):
        if path.name != 'index.json':
            for e in json.loads(path.read_text(encoding='utf-8'))['functions']:
                if e.get('name') and title in e.get('titles', {}):
                    out.setdefault(e['name'], []).extend(e['titles'][title])
    return out


def standing(native, title, address=None):
    """(list, why): where the native's proofs put it for the title."""
    mine = [p for p in native['proofs'] if p['title'] == title and 'before' not in p
            and (not address or int(p['address'], 16) == int(address, 16))]
    parts = []
    if mine:
        p = max(mine, key=lambda p: ('review' not in p, p['date']))
        parts.append(f"proven here ({p['kind']}: {p['compared']:,} calls, 0 different on {p['version']})"
                     + (f", to review: {p['review']}" if 'review' in p else ''))
    others = [t for t in native['proven_in'] if t != title] + [f'{t} (to review)' for t in native['to_review_in'] if t != title]
    if not mine and title in native['proven_in']:
        others.insert(0, f'{title} at another address')
    if others:
        parts.append('proven in ' + ', '.join(others))
    if parts:
        return 'bind_now', '; '.join(parts) + ('' if mine else '; still to prove here')
    old = native['proven_before_change_in']
    return 'work_branch', (f"proven in {', '.join(old)} before its last change ({native['changed']}, {native['changed_by']}): "
                           'to prove again' if old else 'proven in no title')


def missing(native, unread):
    """The layout fields the native's code names and the title's layout lacks."""
    return [f for f in unread if f.split('[')[0] in native.get('layout', [])]


def lists(natives, title, report, unread=(), named=None):
    """{'bind_now', 'work_branch', 'not_to_bind': [(native, address, why)]}; a native is there once an address it has in
    the title (named: names_in's)."""
    out = {'bind_now': [], 'work_branch': [], 'not_to_bind': []}
    for n in natives:
        address, how = place(n, title, report)
        for address, how in [*([(address, how)] if address else []), *copies(n, title, named or {}, address)] or [(None, how)]:
            found = [f for f in n.get('findings', []) if f['title'] in (title, 'any') and f['fixed'] == 'no'
                     and (not address or int(f.get('address', address), 16) == int(address, 16))]
            against = [f for f in found if f['kind'] != 'trap']
            verdict = report.get(n['native'], {}).get('state', 'none') if how.startswith('db/libs') else 'recognised'
            if n['state'] == 'title_code':
                row = 'not_to_bind', address, "the title's own code is kept on purpose, measured faster"
            elif against:
                row = 'not_to_bind', address, '; '.join(f"{f['kind']}: {f['note']}" for f in against)
            elif address is None:
                row = 'not_to_bind', None, how
            elif verdict in ('none', 'similar', 'differs'):
                row = 'not_to_bind', address, f'named there by db/libs, but the recogniser says: {WHY[verdict]}'
            elif 'in' in n:
                row = 'not_to_bind', address, 'no line of its own: it runs inside ' + ', '.join(n['in'])
            else:
                name, why = standing(n, title, address)
                if verdict != 'recognised':
                    how += f'; to check, the recogniser says: {WHY[verdict]}'
                why += f'; found by {how}' + ''.join(f"; trap: {f['note']}" for f in found)
                if not why.startswith('proven here'):
                    lacks = missing(n, unread)
                    whole, entries = [f for f in lacks if '[' not in f], [f for f in lacks if '[' in f]
                    if whole:
                        why += '; the layout lacks ' + ', '.join(whole) + ': it may decline every call'
                    if entries:
                        why += '; the layout lacks ' + ', '.join(entries) + ': it declines if it uses that entry'
                row = name, address, why
            out[row[0]].append((n, row[1], row[2]))
    out['bind_now'].sort(key=lambda r: not r[2].startswith('proven here'))
    out['work_branch'].sort(key=lambda r: not r[0]['proven_before_change_in'])
    return out


def inc(rows, title):
    """The bind lines of a list, by what writes them."""
    lines, generators = [], {}
    for n, address, why in rows:
        generator = n.get('generator', '')
        if generator.startswith('any360_bind_'):
            generators.setdefault(generator, []).append(f"//   {n['native']} {address}: {why}")
            continue
        needs = f" (needs {', '.join(n['settings'])})" if n.get('settings') else ''
        lines.append(f"// {n['native']}: {why}{needs}")
        for i, line in enumerate(n['bind']):
            line = line.replace('<address>', address[2:].upper())
            if '<' in line and any(v in line for v in values(line)):
                source = generator.replace('<title>', title) if generator else "the title's code"
                lines.append(f'// {line}  // values from {source}')
            else:
                lines.append(line if i == 0 else f'// or, for another build: {line}')
    out = []
    for g, names in generators.items():
        out += [f'// In CMakeLists.txt, {g} writes:'] + names + ['']
    return '\n'.join(out + lines) + '\n'


def values(line):
    """The <...> of a line that stand for a title's value (a template's argument has no space and ends in '>')."""
    return [f'<{v}>' for v in ('build', 'table', 'lock', 'fill step', 'kFused or kSplit', 'kA or kB', 'kA to kE',
                               'kNone, kFlushLocals or kSpills', 'reverb address', 'byte step address',
                               'vector step address', 'cursor offset', 'first register', 'no-link byte', 'counts word',
                               'first output word') if f'<{v}>' in line]


def compare(result, bound):
    """What the port binds against the lists: [text]."""
    listed = {int(a, 16): (k, n['native']) for k in result for n, a, _ in result[k] if a}
    out = []
    for name in ('bind_now', 'work_branch', 'not_to_bind'):
        here = {a: n for a, (k, n) in listed.items() if k == name}
        yes = [a for a in here if a in bound]
        out.append(f'{name}: {len(here)} addresses, the port binds {len(yes)}')
        no = [a for a in here if (a in bound) == (name == 'not_to_bind')]
        out += [f"  0x{a:08X} {here[a]}: {'bound' if a in bound else 'not bound'}" for a in sorted(no)]
    extra = sorted(a for a, b in bound.items() if a not in listed)
    out.append(f'bound by the port, in no list: {len(extra)}')
    return out + [f"  0x{a:08X} {bound[a]['handler']}" for a in extra]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('title')
    parser.add_argument('--out', required=True)
    parser.add_argument('--report', help='a report of tools/native_recognise.py --json (else it is run)')
    parser.add_argument('--compare', action='store_true')
    args = parser.parse_args()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    report = Path(args.report) if args.report else out / 'recognised.json'
    if not args.report:
        subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'native_recognise.py'), args.title, '--json', str(report)],
                       check=True)
    result = lists(json.loads(NATIVES.read_text(encoding='utf-8'))['natives'], args.title,
                   json.loads(report.read_text(encoding='utf-8')), [] if args.title == d3d_layout_header.REFERENCE else d3d_layout_header.load(args.title)['unknown'],
                   names_in(args.title))
    for name, head in HEADS.items():
        (out / f'{name}.inc').write_bytes((f'// {RULE}\n// {head}\n\n' + inc(result[name], args.title)).encode('utf-8'))
    (out / 'not_to_bind.txt').write_bytes(
        ''.join(f"{n['native']} {a or '-'}: {why}\n" for n, a, why in result['not_to_bind']).encode('utf-8'))
    print(RULE)
    here = sum(why.startswith('proven here') for _, _, why in result['bind_now'])
    lacking = sum('it may decline every call' in why for name in HEADS for _, _, why in result[name])
    print(f"{args.title}: " + ', '.join(f'{len(rows)} {name}' for name, rows in result.items()) + f' ({out})')
    print(f'proven here: {here}; may decline every call, a layout field unread: {lacking}')
    if args.compare:
        text = '\n'.join(compare(result, native_recognise.port_bindings(native_recognise.config(args.title))))
        (out / 'compare.txt').write_bytes((text + '\n').encode('utf-8'))
        print(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
