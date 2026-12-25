#!/usr/bin/env python3
"""The functions of a title that Any360 already has natives for, recognised in its recompiled code from the same
functions in the other titles (never by address), with the evidence of each match.

    python -I tools/native_recognise.py <title> [--references t1 t2 ...] [--json out.json]

Anchors: every function another title has a name or a binding for that is a native in db/xdk.json (any360 native):
db/xdk_seed.json's addresses, titles/<t>/d3d_names.json, and the bindings of each port (its sources and the binding
files its build writes: ANY360_XDK_BIND*, <TITLE>_BIND_ANY360 / _D3D / _READY / _UNCHECKED), which also give the
handler a native is bound with. Every anchor's body is compared with every function of the title:

  instructions   one a line: branch targets inside the function as offsets from its start, others as EXT, other
                 addresses (0x...) as ADDR; `masked` also turns every number into N.
  exact          the same instructions, numbers included (the address halves lis / addi build, the loads off them and
                 the stack offsets left out): the same function; its callees are compared too (the same masked body).
  layout         the same masked instructions whose only other differences are memory offsets off a non-address
                 register that the two titles' D3D layouts (titles/<t>/d3d_layout.json; Crackdown's is the defaults,
                 the `reference` values) both name as one field: the same function on a device whose fields moved.
  differs        the same masked instructions, other numbers differ (a state number, a mask, a field the layouts do
                 not name): another function of the same shape (a sibling setter) or another build, never bound.
                 A D3D function that marks other state dirty than the anchor is one of these too, whatever its numbers:
                 the bits each ORs into the device's dirty words, named by the group they are in in its own runtime
                 (d3d_dirty.canonical: the groups read from each title's flushes), must be the same.
  similar        no masked match: the closest functions of the whole image (difflib ratio >= 0.75), a variant that
                 needs its own native work.
  none           no function comes close: not linked, or inlined into its callers.

The anchors of one D3D name are held against each other the same way: one that marks no state in common with what most
of them mark is misnamed in its title, printed as a conflict, and not used (all of them when no reading has a majority).
One that marks some of it, or more, is another build's, printed as a variant and used.

An exact or layout match is strong when the body has MIN_INSTRUCTIONS or more and every callee has the same masked
body as the reference's (a thunk that sets arguments and branches on matches wherever the same arguments are set), or
DISTINCT_INSTRUCTIONS or more. A name with strong matches to one function is `recognised`; to several functions
`ambiguous`; with only matches that are not strong `weak`; a function recognised for several native names (a shared
setter) is `shared` for each. An anchor known only by its binding (`bound: <handler>`) is dropped when a native name
is recognised at the same function. Writes a JSON report (name -> evidence) and prints a summary. Standard library
only.
"""
import argparse
import difflib
import hashlib
import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_dirty  # noqa: E402
import inventory  # noqa: E402
from compiled_code import compiled, undefined_macros  # noqa: E402

DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?(?:guest_[a-z0-9]+_)?sub_([0-9A-Fa-f]{8})\)')
HEX = re.compile(r'0x[0-9a-fA-F]{6,8}')
NUMBER = re.compile(r'(?<![A-Za-z_@])-?(?:0x[0-9a-fA-F]+|\d+)')
MEMORY = re.compile(r'(-?\d+)\((r\d+)\)')
BRANCH = re.compile(r'^(b[a-z]*[+-]?)\s')
MIN_INSTRUCTIONS = 3        # a strong match's least instructions (a getter: load, extract, return)
DISTINCT_INSTRUCTIONS = 14  # past this a body is its own evidence even when a callee is another build
BIND_MACRO = re.compile(r'\b(ANY360_XDK_BIND(?:_WITH|_XAUDIO_MIX|_XAUDIO_I3DL2)?|ANY360_MODULE_XDK_BIND|'
                        r'[A-Z0-9]+_BIND_(?:ANY360|D3D|D3D_DRAW|READY|READY_WITH|UNCHECKED))\(')


def config(title):
    for name in ('progress.json', 'pipeline.json'):
        path = ROOT / 'titles' / title / name
        if path.exists():
            data = json.loads(path.read_text(encoding='utf-8'))
            if data.get('generated'):
                return data
    return None


def normalize(start, asm):
    """(instructions, callees): branch targets inside as @offset, outside as EXT (calls listed), addresses ADDR."""
    end = start + 4 * len(asm)
    out, callees = [], []
    for line in asm:
        b = BRANCH.match(line)
        if b:
            def target(m):
                t = int(m.group(0), 16)
                if start <= t < end:
                    return '@%d' % (t - start)
                if b.group(1) in ('bl', 'b'):
                    callees.append(t)
                return 'EXT'
            line = HEX.sub(target, line)
        else:
            line = HEX.sub('ADDR', line)
        out.append(sys.intern(line))
    return tuple(out), tuple(callees)


def cut(asm):
    last = -1
    for i, ins in enumerate(asm):
        if ins.startswith(('blr', 'bctr')) or ins.startswith('b 0x'):
            last = i
    return asm[:last + 1] if last >= 0 else asm


def load(title):
    """address -> (instructions, callees) for every function of the title's generated code, and the static call
    sites (bl) by callee."""
    cfg = config(title)
    bodies, sites = {}, Counter()
    for path in inventory.generated_files(cfg['generated'], '*recomp*.cpp'):
        address, asm = None, []
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            m = DEFINE.match(line)
            if m:
                if address is not None:
                    bodies[address] = normalize(address, cut(asm))
                address, asm = int(m.group(1), 16), []
                continue
            s = line.strip()
            if address is not None and s.startswith('// ') and len(s) > 3 and s[3].isalpha():
                asm.append(s[3:].strip())
                if s.startswith('// bl 0x'):
                    sites[int(s[6:].split()[0], 16)] += 1
        if address is not None:
            bodies[address] = normalize(address, cut(asm))
    return bodies, sites


def masked(body):
    return tuple(NUMBER.sub('N', line) for line in body)


def digest(lines):
    return hashlib.sha1('\n'.join(lines).encode()).hexdigest()


def address_registers(body):
    """For each instruction, the registers holding an address built from lis (until written otherwise)."""
    held, out = set(), []
    for line in body:
        out.append(frozenset(held))
        parts = line.split(None, 1)
        if len(parts) < 2:
            continue
        mnemonic, ops = parts[0], [o.strip() for o in parts[1].split(',')]
        if not ops or not re.fullmatch(r'r\d+', ops[0]) or mnemonic.startswith(('st', 'cmp', 'b', 'tw', 'dcb')):
            continue
        dest = ops[0]
        if mnemonic == 'lis':
            held.add(dest)
        elif mnemonic in ('addi', 'ori', 'mr') and len(ops) > 1 and ops[1] in held:
            held.add(dest)
        else:
            held.discard(dest)
    return out


def differences(ref, title):
    """[(kind, reference value, title value, instruction)] where two bodies of the same masked form differ."""
    out = []
    held = address_registers(ref)
    for i, (a, b) in enumerate(zip(ref, title)):
        if a == b:
            continue
        mnemonic = a.split()[0]
        ops = a.split(None, 1)[1].split(',') if ' ' in a else []
        memory = {m.group(1): m.group(2) for m in MEMORY.finditer(a)}
        for x, y in zip(NUMBER.findall(a), NUMBER.findall(b)):
            if x == y:
                continue
            if mnemonic == 'lis' or (mnemonic in ('addi', 'ori') and len(ops) > 1 and ops[1].strip() in held[i]):
                kind = 'address'
            elif x in memory:
                base = memory[x]
                kind = 'address' if base in held[i] else 'stack' if base == 'r1' else 'field'
            else:
                kind = 'value'
            out.append((kind, int(x, 0), int(y, 0), a))
    return out


def layout(title):
    """field -> offset in the title's D3D runtime: its d3d_layout.json, or for Crackdown (the layout's defaults) the
    reference values another title's layout records."""
    path = ROOT / 'titles' / title / 'd3d_layout.json'
    if path.exists():
        data = json.loads(path.read_text(encoding='utf-8'))
        return {f: e['value'] for f, e in data.get('fields', {}).items()}
    out = {}
    for other in sorted((ROOT / 'titles').glob('*/d3d_layout.json')):
        data = json.loads(other.read_text(encoding='utf-8'))
        if data.get('reference', 'crackdown') == title:
            for f, e in data.get('fields', {}).items():
                if 'reference' in e:
                    out.setdefault(f, e['reference'])
    return out


def explained(diffs, ref_layout, title_layout):
    """The fields both layouts name for every field difference, or None when one is not named or a value differs."""
    fields = []
    for kind, x, y, _ in diffs:
        if kind in ('address', 'stack'):
            continue
        if kind != 'field':
            return None
        names = [f for f, v in ref_layout.items() if v == x and title_layout.get(f) == y]
        if not names:
            return None
        fields.append(names[0])
    return fields


def dirty_groups(bodies):
    """Where the title's runtime keeps each group of dirty bits ({group: (word, top bit)}), from its flushes."""
    return d3d_dirty.groups({a: body for a, (body, _) in bodies.items()})[0]


def dirty(body, placed):
    """(the state a function marks dirty, by group; None when a mark is in no group read, the marks as text)."""
    found = {o: b for o, b in d3d_dirty.marks(body).items() if o < 64}
    named = d3d_dirty.canonical(found, placed)
    return named, d3d_dirty.canonical_text(named) if named is not None else d3d_dirty.text(found)


def same_dirty(a, b, a_placed, b_placed):
    """Two dirty() readings mark the same state; marks in a group not read are the same only as the same bits of runtimes
    that keep their groups at the same places."""
    if a[0] is None or b[0] is None:
        return a == b and a_placed == b_placed
    return a[0] == b[0]


def anchor_conflicts(readings):
    """(the anchors to leave out, the anchors of another build), of {anchor: the state it marks (None: not read)} for one
    name, against the reading more than half of them have; all of them left out when none has. An anchor with no
    constant mark says nothing."""
    readings = {k: {m for m in v if m[1] is not None} for k, v in readings.items() if v}
    readings = {k: frozenset(v) for k, v in readings.items() if v}
    count = Counter(readings.values())
    if len(count) < 2:
        return set(), set()
    best, n = count.most_common(1)[0]
    if 2 * n <= sum(count.values()):
        shared = frozenset.intersection(*(frozenset(g for g, _ in v) for v in count))
        return (set(), set(readings)) if shared else (set(readings), set())
    others = {k: v for k, v in readings.items() if v != best}
    common = {k for k, v in others.items() if any(g == h and a & b for g, a in v for h, b in best)}
    return set(others) - common, common


def handler_of(macro, text):
    """The handler expression as ANY360_XDK_BIND takes it (in any360::host::rexglue::xdk), and its namespace."""
    h = ' '.join(text.split())
    space = 'd3d_draw' if re.search(r'_BIND_D3D(?:_DRAW)?$', macro) else 'xdk'
    if h.startswith('dd::'):
        space, h = 'd3d_draw', h[4:]
    h = h.replace('xn::', '')
    h = re.sub(r'(?<![\w:])xs::', '::any360::host::rexglue::xdk::d3d_state::', h)
    h = re.sub(r'(?<![\w:])d3d_state::', '::any360::host::rexglue::xdk::d3d_state::', h)
    h = re.sub(r'(?<![\w:])any360::xdk::', '::any360::xdk::', h)
    h = re.sub(r'(?<![\w:])D3dBlendField::', '::any360::xdk::D3dBlendField::', h)
    return h, space


def split_args(inner):
    parts, depth, cur = [], 0, ''
    for ch in inner:
        if ch in '(<':
            depth += 1
        elif ch in ')>':
            depth -= 1
        if ch == ',' and depth == 0:
            parts.append(cur)
            cur = ''
        else:
            cur += ch
    parts.append(cur)
    return parts


def port_bindings(cfg):
    """address -> {macro, handler, namespace, values, file} of every Any360 binding of a port (sources and the binding
    files its build writes)."""
    out = {}
    roots = [Path(p) for p in cfg.get('port_src', []) if Path(p).exists()]
    files = [p for r in roots for p in sorted(r.rglob('*')) if p.suffix in ('.cpp', '.h', '.inc')]
    files += [p for r in roots for p in sorted((r.parent / 'out' / 'build').glob('*_x*_*.cpp'))]
    texts = {p: p.read_text(encoding='utf-8', errors='replace') for p in files}
    undefined = undefined_macros(texts.values(), roots[0]) if roots else set()
    for path in files:
        text = compiled(texts[path], undefined)
        for m in BIND_MACRO.finditer(text):
            line_start = text.rfind('\n', 0, m.start()) + 1
            if text[line_start:m.start()].strip().startswith(('#', '//')):
                continue
            depth, i = 1, m.end()
            while i < len(text) and depth:
                depth += {'(': 1, ')': -1}.get(text[i], 0)
                i += 1
            parts = split_args(text[m.end():i - 1])
            a = re.fullmatch(r'\s*(?:sub_|0x)?([0-9A-Fa-f]{8})\s*', parts[0])
            if not a or len(parts) < 2:
                continue
            macro = m.group(1)
            if macro.startswith('ANY360_XDK_BIND_XAUDIO'):
                handler, space, values = macro, 'xdk', [p.strip() for p in parts[1:]]
            else:
                handler, space = handler_of(macro, parts[1])
                values = [p.strip() for p in parts[2:]]
            out.setdefault(int(a.group(1), 16), {'macro': macro, 'handler': handler, 'namespace': space,
                                                 'values': values, 'file': path.name})
    return out


def descriptions():
    """D3D name -> the description the titles' d3d_names.json give it."""
    out = {}
    for path in sorted((ROOT / 'titles').glob('*/d3d_names.json')):
        for a, v in json.loads(path.read_text(encoding='utf-8')).items():
            if a.startswith('0x') and len(v) > 1 and v[1]:
                out.setdefault(v[0], v[1])
    return out


def write_d3d_names(path, report, title):
    """The title's d3d_names.json with every recognised D3D function added (address -> [name, description, how]),
    one entry a line. A recognised name replaces an entry at its address and the name's entry at another address;
    the other entries are kept."""
    old = json.loads(path.read_text(encoding='utf-8')) if path.exists() else {}
    about = descriptions()
    new = {}
    for name, e in report.items():
        if e['library'] != 'D3D' or e['state'] != 'recognised' or name.startswith('bound: '):
            continue
        refs = sorted({f['reference'] for f in e['evidence']})
        how = ('the same instructions as ' if e['level'] == 'exact' else 'the same instructions on moved fields as ') + \
            ', '.join(r + "'s" for r in refs) + ' (tools/native_recognise.py' + \
            ('' if e['level'] == 'exact' else ': ' + e['evidence'][0]['why']) + ')'
        new[e['address']] = [name, about.get(name, ''), how]
    names = {v[0] for v in new.values()}
    entries = {a: v for a, v in old.items() if a.startswith('0x') and a not in new and v[0] not in names}
    entries.update(new)
    comment = old.get('_comment', f'Names of {title}\'s XDK D3D runtime functions.')
    if 'tools/native_recognise.py' not in comment:
        comment += (' Entries whose third field names tools/native_recognise.py: the same function as the named one of '
                    'the titles listed, numbers included, or with only device fields both titles\' layouts name moved.')
    lines = ['{', ' "_comment": ' + json.dumps(comment, ensure_ascii=False) + ',']
    keys = sorted(entries)
    lines += [f' "{a}": ' + json.dumps(entries[a], ensure_ascii=False) + (',' if i + 1 < len(keys) else '')
              for i, a in enumerate(keys)]
    path.write_text('\n'.join(lines + ['}']) + '\n', encoding='utf-8')
    print(f'{path}: {len(new)} recognised, {len(entries)} entries')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('title')
    parser.add_argument('--references', nargs='*')
    parser.add_argument('--json')
    parser.add_argument('--d3d-names', help='titles/<title>/d3d_names.json to add the recognised D3D functions to')
    args = parser.parse_args()
    titles = sorted(p.name for p in (ROOT / 'titles').iterdir() if (p / 'modules.json').exists() and config(p.name))
    references = args.references or [t for t in titles if t != args.title]

    xdk = json.loads((ROOT / 'db' / 'xdk.json').read_text(encoding='utf-8'))
    native = {f['name']: f for f in xdk if f.get('any360') == 'native'}

    anchors = defaultdict(set)  # name -> {(reference title, address)}
    bindings = {}
    for t in references:
        names_path = ROOT / 'titles' / t / 'd3d_names.json'
        names = json.loads(names_path.read_text(encoding='utf-8')) if names_path.exists() else {}
        by_address = {}
        for f in native.values():
            if t in f['titles']:
                by_address[int(f['titles'][t], 16)] = f['name']
        for a, v in names.items():
            if a.startswith('0x'):
                by_address.setdefault(int(a, 16), v[0])
        for a, name in by_address.items():
            if name in native:
                anchors[name].add((t, a))
        for a, b in port_bindings(config(t)).items():
            bindings[(t, a)] = b
            anchors[by_address.get(a) or 'bound: ' + b['handler']].add((t, a))

    reference_bodies = {}
    placed = {}  # title -> its dirty groups
    for t in references:
        wanted = {a for pairs in anchors.values() for (tt, a) in pairs if tt == t}
        if not wanted:
            continue
        bodies, _ = load(t)
        placed[t] = dirty_groups(bodies)
        for a in wanted:
            if a in bodies:
                body, callees = bodies[a]
                reference_bodies[(t, a)] = (body, [digest(masked(bodies[c][0])) if c in bodies else '' for c in callees])
        del bodies
        print(f'{t}: {len(wanted)} anchors', file=sys.stderr)

    bodies, sites = load(args.title)
    title_placed = dirty_groups(bodies)
    by_masked = defaultdict(list)
    masked_of = {}
    for a, (body, _) in bodies.items():
        masked_of[a] = masked(body)
        by_masked[digest(masked_of[a])].append(a)
    title_layout = layout(args.title)
    layouts = {}

    def library_of(name, key):
        if name in native:
            return native[name]['library']
        b = bindings.get(key, {})
        h = b.get('handler', '')
        if h.startswith('D3d') or b.get('namespace') == 'd3d_draw':
            return 'D3D'
        if 'XAUDIO' in h or h.startswith('XAudio'):
            return 'XAudio'
        if h.startswith(('Xapi', 'XMem')):
            return 'XAPI'
        return 'CRT'

    report = {}
    for name in sorted(anchors):
        keys = sorted(k for k in anchors[name] if k in reference_bodies and len(reference_bodies[k][0]) >= 2)
        if not keys:
            continue
        library = library_of(name, keys[0])
        found, similar, conflicts = [], [], []
        marked = {k: dirty(reference_bodies[k][0], placed[k[0]]) for k in keys} if library == 'D3D' else {}
        if name in native:
            misnamed, variants = anchor_conflicts({k: v[0] for k, v in marked.items()})
            conflicts = [{'reference': t, 'reference_address': f'0x{a:08X}', 'marks': marked[(t, a)][1]}
                         for (t, a) in sorted(misnamed)]
            if conflicts:
                others = sorted({marked[k][1] for k in keys if k not in misnamed})
                print(f'conflict {name}: ' + ', '.join(f"{c['reference']} {c['reference_address']} marks {c['marks']}"
                                                       for c in conflicts) + '; the others ' + ' or '.join(others or ['none']))
            if variants:
                others = sorted({marked[k][1] for k in keys if k not in misnamed and k not in variants})
                print(f'variant {name}: ' + ', '.join(f'{t} 0x{a:08X} marks {marked[(t, a)][1]}'
                                                      for (t, a) in sorted(variants)) + '; the others ' + ' or '.join(others or ['none']))
            keys = [k for k in keys if k not in misnamed]
        for (t, a) in keys:
            body, callee_digests = reference_bodies[(t, a)]
            mk = masked(body)
            same = by_masked.get(digest(mk), [])
            for c in same:
                tbody, tcallees = bodies[c]
                diffs = differences(body, tbody)
                tdig = [digest(masked_of[x]) if x in masked_of else '' for x in tcallees]
                callees_same = sum(1 for x, y in zip(callee_digests, tdig) if x and x == y)
                kinds = Counter(k for k, *_ in diffs)
                if set(kinds) <= {'address', 'stack'}:
                    level, why = 'exact', 'same instructions'
                else:
                    if t not in layouts:
                        layouts[t] = layout(t)
                    fields = explained(diffs, layouts[t], title_layout)
                    if fields is not None:
                        level, why = 'layout', 'fields moved: ' + ', '.join(sorted(set(fields)))
                    else:
                        level = 'differs'
                        why = '; '.join(sorted({f'{k} {x}->{y}' for k, x, y, _ in diffs
                                                if k not in ('address', 'stack')}))[:300]
                if level != 'differs' and marked:
                    theirs = dirty(tbody, title_placed)
                    if not same_dirty(marked[(t, a)], theirs, placed[t], title_placed):
                        level, why = 'differs', f'marks {marked[(t, a)][1]}->{theirs[1]}'
                found.append({'level': level, 'address': f'0x{c:08X}', 'reference': t,
                              'reference_address': f'0x{a:08X}', 'instructions': len(body),
                              'callees': f'{callees_same} of {len(callee_digests)} the same', 'why': why})
            if not same:
                for c, tmk in masked_of.items():
                    if abs(len(tmk) - len(mk)) > max(8, len(mk) // 4):
                        continue
                    sm = difflib.SequenceMatcher(None, mk, tmk, autojunk=False)
                    if sm.real_quick_ratio() < 0.75 or sm.quick_ratio() < 0.75:
                        continue
                    r = sm.ratio()
                    if r >= 0.75:
                        similar.append((round(r, 3), f'0x{c:08X}', t, f'0x{a:08X}'))
        entry = {'library': library, 'native': name in native, 'matches': found}
        if conflicts:
            entry['conflicts'] = conflicts
        entry['bindings'] = [dict(bindings[k], title=k[0], at=f'0x{k[1]:08X}') for k in sorted(anchors[name])
                             if k in bindings]
        for f in found:
            calls = int(f['callees'].split(' of ')[1].split()[0])
            same = int(f['callees'].split(' of ')[0])
            f['strong'] = f['level'] in ('exact', 'layout') and f['instructions'] >= MIN_INSTRUCTIONS and \
                (same == calls or f['instructions'] >= DISTINCT_INSTRUCTIONS)
        strong = sorted({f['address'] for f in found if f['strong']})
        if len(strong) == 1:
            entry['state'], entry['address'] = 'recognised', strong[0]
            mine = [f for f in found if f['strong'] and f['address'] == strong[0]]
            entry['level'] = 'exact' if any(f['level'] == 'exact' for f in mine) else 'layout'
            entry['evidence'] = mine
            entry['call_sites'] = sites.get(int(strong[0], 16), 0)
        elif strong:
            entry['state'], entry['addresses'] = 'ambiguous', strong
        elif any(f['level'] in ('exact', 'layout') for f in found):
            entry['state'] = 'weak'
        elif found:
            entry['state'] = 'differs'
        elif similar:
            similar.sort(reverse=True)
            seen, top = set(), []
            for s in similar:
                if s[1] not in seen:
                    seen.add(s[1])
                    top.append(list(s))
            entry['state'], entry['similar'] = 'similar', top[:3]
        else:
            entry['state'] = 'none'
        report[name] = entry

    named = {e['address'] for e in report.values() if e['native'] and e['state'] == 'recognised'}
    for name in [n for n, e in report.items() if not e['native'] and e.get('address') in named]:
        del report[name]
    owners = defaultdict(list)
    for name, e in report.items():
        if e['state'] == 'recognised' and e['native']:
            owners[e['address']].append(name)
    for address, names in owners.items():
        if len(names) > 1:
            for n in names:
                report[n]['state'] = 'shared'
                report[n]['shared_with'] = [x for x in names if x != n]

    counts = Counter((e['library'], e['state']) for e in report.values() if e['native'])
    for (lib, state), n in sorted(counts.items()):
        print(f'{lib:8} {state:11} {n}')
    print(f'{sum(1 for e in report.values() if not e["native"])} bound functions with no native name in db/xdk.json')
    if args.json:
        Path(args.json).write_text(json.dumps(report, indent=1) + '\n', encoding='utf-8')
    if args.d3d_names:
        write_d3d_names(Path(args.d3d_names), report, args.title)
    return 0


if __name__ == '__main__':
    sys.exit(main())
