#!/usr/bin/env python3
"""The functions of a title that Any360 already has natives for, recognised in its recompiled code from the same
functions in the other titles (never by address), with the evidence of each match.

    python -I tools/native_recognise.py <title> [--references t1 t2 ...] [--json out.json]
    python -I tools/native_recognise.py <title> --candidates <list> [--top 4] [--references ...] [--json out.json]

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
  similar        no masked match: the closest functions of the whole image (difflib ratio >= 0.75), a variant that
                 needs its own native work.
  none           no function comes close: not linked, or inlined into its callers.

An exact or layout match is strong when the body has MIN_INSTRUCTIONS or more and every callee has the same masked
body as the reference's (a thunk that sets arguments and branches on matches wherever the same arguments are set), or
DISTINCT_INSTRUCTIONS or more. A name with strong matches to one function is `recognised`; to several functions
`ambiguous`; with only matches that are not strong `weak`; a function recognised for several native names (a shared
setter) is `shared` for each. An anchor known only by its binding (`bound: <handler>`) is dropped when a native name
is recognised at the same function. Writes a JSON report (name -> evidence) and prints a summary. Standard library
only.

--candidates checks proposed names instead, native or not: <list> is a file whose lines start with an address and a
name (tab separated; other lines ignored) or ADDRESS=name words joined by commas. Each function is compared, operands
included, with every function of the other titles that has the same mnemonics, the closest first and the named ones
always shown: the operands that differ once registers are renamed (a field both layouts name with its name; the lines
that build or use an absolute address in both left out; branch targets inside the function compared), then its
callees. It prints evidence, never a verdict: siblings and thunks can be identical, and callers, constants and callees
decide between them.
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
import inventory  # noqa: E402
import xdk_crt  # noqa: E402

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


def cut(address, asm):
    """A function's own lines, without the code the recompiler merged after it (xdk_crt.function_end)."""
    last = -1
    for i, ins in enumerate(asm):
        if ins.startswith(('blr', 'bctr')) or ins.startswith('b 0x'):
            last = i
    asm = asm[:last + 1] if last >= 0 else asm
    own = [i for i, ins in enumerate(asm) if ins[0].islower()]  # not the comments a patched function holds
    end = xdk_crt.function_end(address, [asm[i] for i in own])
    return asm[:own[end - 1] + 1] if own else asm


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
                    bodies[address] = normalize(address, cut(address, asm))
                address, asm = int(m.group(1), 16), []
                continue
            s = line.strip()
            if address is not None and s.startswith('// ') and len(s) > 3 and s[3].isalpha():
                asm.append(s[3:].strip())
                if s.startswith('// bl 0x'):
                    sites[int(s[6:].split()[0], 16)] += 1
        if address is not None:
            bodies[address] = normalize(address, cut(address, asm))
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


VALUE = re.compile(r'(?<![\w.])-?(?:0x[0-9a-fA-F]+|\d+)\b')  # an operand's numbers, registers left out
FIXED_REGISTERS = {'r1', 'r2', 'r13'}                        # the stack, the small data areas: never renamed


def instructions(body):
    """A body without the comments a patched function holds between its instructions."""
    return tuple(line for line in body if line[0].islower())


def mnemonics(body):
    return tuple(line.split(None, 1)[0] for line in body)


def canonical(body):
    """The body with its general registers numbered in order of appearance: two bodies that differ only by a
    consistent choice of registers are the same."""
    names = {}

    def rename(m):
        r = m.group(0)
        return r if r in FIXED_REGISTERS else names.setdefault(r, f'R{len(names)}')
    return [re.sub(r'\br\d+\b', rename, line) for line in body]


def address_lines(body):
    """The indexes of the lines that build or use an absolute address of an image (lis of 0x8000-0xBFFF, then the low
    half added, or'ed or used as an offset). Other lis are constants."""
    high, out = set(), set()
    for i, line in enumerate(body):
        mnemonic, _, rest = line.partition(' ')
        ops = [o.strip() for o in rest.split(',')]
        if mnemonic == 'lis':
            if -32768 <= int(ops[1], 0) < -16384:
                high.add(ops[0])
                out.add(i)
            else:
                high.discard(ops[0])
            continue
        m = MEMORY.search(line)
        base = m.group(2) if m else ops[1] if mnemonic in ('addi', 'ori') and len(ops) > 2 else None
        if base in high:
            out.add(i)
        if ops[0] in high and not mnemonic.startswith(('st', 'cmp', 'b')):
            high.discard(ops[0])
    return out


def operand_differences(ref, title, ref_layout=None, title_layout=None):
    """[(reference value, title value, field, reference line, title line)] of two bodies with the same mnemonics;
    'register' or 'target' as both values where a line differs by no number."""
    ref_layout, title_layout = ref_layout or {}, title_layout or {}
    a_address, b_address = address_lines(ref), address_lines(title)
    out = []
    for i, (a, b) in enumerate(zip(canonical(ref), canonical(title))):
        if a == b or (i in a_address and i in b_address):
            continue
        found = [(x, y) for x, y in zip(VALUE.findall(a), VALUE.findall(b)) if x != y]
        memory = '(' in a or a.startswith('addi ')
        for x, y in found or [('target', 'target') if BRANCH.match(a) else ('register', 'register')]:
            field = next((f for f, v in ref_layout.items() if str(v) == x and str(title_layout.get(f)) == y), '') \
                if memory else ''
            out.append((x, y, field, ref[i], title[i]))
    return out


def differing(diffs):
    return f'{len(diffs)} operand{"s differ" if len(diffs) > 1 else " differs"}'


def callee_state(ref, title):
    """How close two callees are: `import or none` when one has no body."""
    if ref is None or title is None:
        return 'import or none'
    ref, title = instructions(ref), instructions(title)
    if mnemonics(ref) != mnemonics(title):
        return f'other code ({len(ref)} and {len(title)} instructions)'
    diffs = operand_differences(ref, title)
    return differing(diffs) if diffs else 'same'


def read_candidates(text):
    """address -> proposed name, from a list's text or ADDRESS=name words."""
    out = {}
    for line in text.splitlines() if '\t' in text or '\n' in text else text.replace('=', '\t').split(','):
        m = re.match(r'\s*(?:0x)?([0-9A-Fa-f]{8})\t([^\t]*)', line)
        if m:
            out[int(m.group(1), 16)] = m.group(2).strip()
    return out


def compare_candidates(wanted, bodies, title_layout, references):
    """address -> its comparisons, the closest first. references: (title, bodies, sites, names, layout) one at a time,
    bodies as load gives them."""
    by_shape = defaultdict(list)
    out = {}
    for a in wanted:
        out[a] = []
        if a in bodies and bodies[a][0]:
            by_shape[mnemonics(instructions(bodies[a][0]))].append(a)
    for reference, others, sites, names, ref_layout in references:
        for b, (raw, ref_callees) in others.items():
            ref = instructions(raw)
            for a in by_shape.get(mnemonics(ref), ()):
                title = instructions(bodies[a][0])
                diffs = operand_differences(ref, title, ref_layout, title_layout)
                callees = [{'title': f'0x{x:08X}', 'reference': f'0x{y:08X}', 'name': names.get(y, ''),
                            'state': callee_state(others.get(y, (None,))[0], bodies.get(x, (None,))[0])}
                           for x, y in zip(bodies[a][1], ref_callees)]
                out[a].append({'reference': reference, 'address': f'0x{b:08X}', 'name': names.get(b, ''),
                               'call_sites': sites.get(b, 0), 'differences': diffs, 'callees': callees})
    for rows in out.values():
        rows.sort(key=lambda r: (len(r['differences']), not r['name'], r['reference'], r['address']))
    return out


def print_candidates(title, wanted, names, bodies, sites, compared, top):
    for a, proposed in wanted.items():
        body = instructions(bodies[a][0]) if a in bodies else ()
        print(f'\n{title} 0x{a:08X} {proposed}: {len(body)} instructions, {sites.get(a, 0)} call sites, '
              f'named {names.get(a) or "nothing"}' + ('' if a in bodies else ': no function starts here'))
        shown = 0
        for i, row in enumerate(compared[a]):
            if i >= top and not row['name']:
                continue
            shown += 1
            diffs = row['differences']
            print(f'  {row["reference"]} {row["address"]} {row["name"] or "(unnamed)"}, {row["call_sites"]} call sites: '
                  + (differing(diffs) if diffs else 'identical'))
            grouped = {}
            for x, y, field, ref, line in diffs:
                grouped.setdefault((x, y, field), []).append(line if x != y else f'{ref} there, {line} here')
            for (x, y, field), lines in list(grouped.items())[:8]:
                what = f'{x} -> {y}{" " + field if field else ""}' if x != y else f'another {x}'
                print(f'      {what}, {len(lines)} time{"s" if len(lines) > 1 else ""}: {lines[0]}')
            if len(grouped) > 8:
                print(f'      and {len(grouped) - 8} other kinds')
            for c in {c['title']: c for c in row['callees']}.values():
                print(f'      calls {c["title"]}, there {c["reference"]} {c["name"] or "(unnamed)"}: {c["state"]}')
        if len(compared[a]) > shown:
            print(f'  and {len(compared[a]) - shown} unnamed functions with the same mnemonics')
        if not compared[a] and body:
            print('  no function of the other titles has these mnemonics')


def candidates(title, wanted, references, top, json_path):
    import library_progress as lp
    seed = lp.load(ROOT / 'db' / 'xdk_seed.json', {'functions': []})['functions']
    bodies, sites = load(title)

    def scanned():
        for t in references:
            print(f'{t}: compared', file=sys.stderr)
            yield (t, *load(t), lp.names_by_address(t, seed), layout(t))
    compared = compare_candidates(wanted, bodies, layout(title), scanned())
    print_candidates(title, wanted, lp.names_by_address(title, seed), bodies, sites, compared, top)
    if json_path:
        report = {f'0x{a:08X}': {'proposed': wanted[a], 'matches': rows} for a, rows in compared.items()}
        Path(json_path).write_text(json.dumps(report, indent=1) + '\n', encoding='utf-8')
    return 0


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
    for path in files:
        text = path.read_text(encoding='utf-8', errors='replace')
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
    parser.add_argument('--candidates', help='a list of proposed names (a file, or ADDRESS=name,...) to compare')
    parser.add_argument('--top', type=int, default=4, help='unnamed functions shown for a candidate')
    args = parser.parse_args()
    titles = sorted(p.name for p in (ROOT / 'titles').iterdir() if (p / 'modules.json').exists() and config(p.name))
    references = args.references or [t for t in titles if t != args.title]
    if args.candidates:
        wanted = read_candidates(args.candidates if '=' in args.candidates else
                                 Path(args.candidates).read_text(encoding='utf-8'))
        if not wanted:
            parser.error('--candidates: no line with an address and a name')
        return candidates(args.title, wanted, references, args.top, args.json)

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
    for t in references:
        wanted = {a for pairs in anchors.values() for (tt, a) in pairs if tt == t}
        if not wanted:
            continue
        bodies, _ = load(t)
        for a in wanted:
            if a in bodies:
                body, callees = bodies[a]
                reference_bodies[(t, a)] = (body, [digest(masked(bodies[c][0])) if c in bodies else '' for c in callees])
        del bodies
        print(f'{t}: {len(wanted)} anchors', file=sys.stderr)

    bodies, sites = load(args.title)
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
        found, similar = [], []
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
