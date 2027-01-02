#!/usr/bin/env python3
"""Every library function a title links, one database entry per function shared by all the titles that link it:
db/libs/<library>.json, db/libs/index.json.

A title's library functions are those inside its library and middleware ranges (titles/<title>/modules.json, kinds
library and middleware), plus the functions outside them whose code is the same as a ranged function of one library
in other titles (MATCH_MIN instructions or more; MATCH_SHORT or more when MATCH_TITLES titles have it in that
library's range; MATCH_COPIES copies or fewer outside the title's ranges, since code repeated more often is generic
code that the compiler or a template emits everywhere, not a library function). The title must have a range of that
library; for an XDK library, which every title links in part, MATCH_TITLES titles that range the function do as well.
A middleware's range also holds the templates it instantiates (std::string, std::map), which any title has. Plus the
library code inlined into the title's own functions (the D3D PM4 packets a title function builds itself, as tools/d3d_inventory.py finds them, and the functions listed in titles/<title>/library_inlined.json).

Identity. A function is its instructions as the generated code comments them, cut after its last return, with what
relinking changes masked: call and branch targets outside the function (branches inside it become offsets from its
start), the immediate of every lis and the low half paired with it (addi / ori / a load or store based on that
register). Registers, struct offsets and other immediates stay. Its key is that body's hash; a function shorter than
MATCH_MIN that calls others adds, in call order, the body hashes of its callees (imports and register save helpers by
name), a longer one the names of the imports it calls (SetEvent and ReleaseMutex differ by nothing else). Entries are
keyed by library and key: the same function in two titles (or twice in one title) is one entry,
with every address. A name comes from db/xdk_seed.json, the titles' d3d_names.json / crt_names.json and the bound
functions of db/library_progress.json. A name given to one address is every copy's when it is the entry's only name and
the body tells functions apart; otherwise it stays at the addresses it was given to and the other copies have none.
`generic` marks an entry whose body does not: under MATCH_MIN instructions and ranged in two libraries (any getter of a
global: GetProcessHeap, __pctype_func), or under NAME_MIN with no second proof (an import called, a callee of MATCH_MIN
instructions or more, or one copy a module in that library's range of MATCH_TITLES titles). Entries of one library with the same
name are one entry (`<library>:<name>`, its keys in `variants`): a named function is ported once whatever its
copies' differences (another SDK's struct layout). A range of kind middleware without a category of its own is its
own library, by the range's name (Kynapse, SpeedTree ...).

Rank. Measured where a title's function profile has the function (titles/<title>/hot_functions.csv: own_ms_per_s, the
time a second of the run under the function itself, and calls_per_s), else the static call sites in the title's
generated code (direct calls only: virtual calls and function pointers are not counted).

Status: `not ported` / `native` / `limit` / `100x`. native: a title's port binds one of its addresses to a native of
Any360 (db/library_progress.json's bound list), or its name is a native of layer/sys/native.json; limit / 100x: its
proof in docs/perf/functions.json (tools/library_progress.py's rule).

--refresh reads the generated code of every title on this machine (titles/<title>/progress.json, read only; a cache a
title in $ANY360_LIBRARY_INVENTORY_CACHE or out/library_inventory) and writes the entries of the populated titles
(--title, else those of db/libs/index.json), with the other titles' addresses of the same functions. Without
--refresh the files are read again and the names and status joined anew. Both write db/libs/QUEUE-<title>.md for each
populated title.

  python -I tools/library_inventory.py [--refresh] [--title fable2 ...]
"""
import argparse
import csv
import hashlib
import json
import os
import pickle
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import inventory  # noqa: E402
import library_progress as lp  # noqa: E402

TITLES = ROOT / 'titles'
LIBS = ROOT / 'db' / 'libs'
NATIVE = ROOT / 'layer' / 'sys' / 'native.json'
CACHE = Path(os.environ.get('ANY360_LIBRARY_INVENTORY_CACHE') or ROOT / 'out' / 'library_inventory')
CACHE_VERSION = 4
MATCH_MIN = 14
MATCH_TITLES = 3
MATCH_SHORT = 6
MATCH_COPIES = 3
NAME_MIN = 8
THUNK_MAX = 4
STATUSES = ['not ported', 'native', 'limit', '100x']

START = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?(?:guest_[a-z0-9]+_)?sub_([0-9A-Fa-f]{8})\)')
CALL = re.compile(r'\b(?:guest_[a-z0-9]+_)?sub_([0-9A-Fa-f]{8})\(ctx, base\)|\b__imp__([A-Za-z0-9_]+)\(ctx, base\)'
                  r'|\b(__(?:save|rest)[a-z]+_?\d*)\(ctx, base\)')
HELPER = re.compile(r'__(?:save|rest)')
HEX = re.compile(r'0x([0-9a-fA-F]{6,8})\b')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ORI = re.compile(r'^ori (r\d+),(r\d+),(\d+)$')
BASED = re.compile(r'(-?\d+)\((r\d+)\)')
ADD_IMM = re.compile(r'^(addi|addic|ori|oris|xori) (r\d+),(r\d+),(-?\d+)$')
PM4_OPS = {0x10, 0x21, 0x22, 0x25, 0x26, 0x27, 0x2B, 0x2D, 0x2E, 0x2F, 0x36, 0x37, 0x3A, 0x3B, 0x3C, 0x3E, 0x3F, 0x41,
           0x45, 0x46, 0x48, 0x50, 0x54, 0x58, 0x5A, 0x5B, 0x5C, 0x60, 0x61, 0x62, 0x63}
SLUGS = {'D3D runtime': 'd3d', 'D3DX / XGraphics': 'd3dx', 'CRT': 'crt', 'XAPI': 'xapi', 'audio (XAudio, XMA)': 'audio',
         'Xbox Live and voice (XOnline, XHV)': 'xbox-live', 'libpng / zlib': 'libpng-zlib',
         'kernel import thunks': 'import-thunks', 'Lua': 'lua', 'Havok': 'havok', 'Bink': 'bink', 'CRI': 'cri',
         'Boost': 'boost', 'FMOD': 'fmod', 'PhysX': 'physx', 'other middleware': 'other-middleware'}
VERSION = re.compile(r'\b(\d+\.(?:\d+\.)*(?:\d+|x)(?:-r\d+)?)\b')


def slug(library):
    return SLUGS.get(library) or re.sub(r'[^a-z0-9]+', '-', library.lower()).strip('-')


def load(path, default=None):
    return json.loads(path.read_text(encoding='utf-8')) if path.exists() else default


def masked_body(lines, start):
    """The instructions of one function with the link-dependent fields masked (the module docstring's rule), cut after
    its last return."""
    end = start + 4 * len(lines)
    lis = set()
    out = []
    for text in lines:
        text = HEX.sub(lambda m: f'L{int(m.group(1), 16) - start:+d}' if start <= int(m.group(1), 16) < end else 'A',
                       text)
        mnemonic, _, operands = text.partition(' ')
        ops = operands.split(',') if operands else []
        m = LIS.match(text)
        if m:
            lis.add(m.group(1))
            out.append(f'lis {m.group(1)},H')
            continue
        m = ADD_IMM.match(text)
        if m and m.group(3) in lis:
            text = f'{m.group(1)} {m.group(2)},{m.group(3)},H'
        else:
            text = BASED.sub(lambda b: f'H({b.group(2)})' if b.group(2) in lis else b.group(0), text)
        if ops and not mnemonic.startswith(('st', 'cmp', 'b', 'tw', 'dc', 'icbi', 'mt')) and ops[0] in lis:
            lis.discard(ops[0])
        out.append(text)
    last = -1
    for i, text in enumerate(out):
        if text.startswith(('blr', 'bctr ', 'b A')) or text in ('bctr', 'b A'):
            last = i
    return out[:last + 1] if last >= 0 else out


def digest(text):
    return hashlib.sha1(text.encode()).hexdigest()[:16]


def pm4_packets(lines):
    """True when the instructions build a type-3 PM4 header (lis 0xC0xx then ori with a known opcode)."""
    pending = set()
    for text in lines:
        m = LIS.match(text)
        if m:
            v = int(m.group(2)) & 0xFFFF
            (pending.add if 0xC000 <= v <= 0xC040 else pending.discard)(m.group(1))
            continue
        m = ORI.match(text)
        if m and m.group(2) in pending and (int(m.group(3)) >> 8) & 0x7F in PM4_OPS:
            return True
    return False


def scan_files(files):
    """address -> (instructions, body hash, call tokens, builds PM4, own instructions: those of the masked body), and
    address -> direct call sites, from a title's generated files."""
    functions, sites = {}, Counter()
    for path in files:
        address, lines, calls = None, [], []

        def close():
            if address is not None:
                body = masked_body(lines, address)
                functions[address] = (len(lines), digest('\n'.join(body)), tuple(calls), pm4_packets(lines), len(body))

        with open(path, encoding='utf-8', errors='replace') as f:
            for raw in f:
                m = START.match(raw)
                if m:
                    close()
                    address, lines, calls = int(m.group(1), 16), [], []
                    continue
                if address is None:
                    continue
                stripped = raw.strip()
                if stripped.startswith('// '):
                    lines.append(stripped[3:].strip())
                    continue
                for c in CALL.finditer(stripped):
                    if c.group(1):
                        target = int(c.group(1), 16)
                        sites[target] += 1
                        calls.append(target)
                    else:
                        calls.append(c.group(2) or c.group(3))
        close()
    return functions, sites


def keys(functions):
    """address -> identity key: the body hash and, in call order, the callees' body hashes and the imports' names; past
    MATCH_MIN instructions the imports' names only."""
    out = {}
    for address, (n, body, calls, *_) in functions.items():
        if n < MATCH_MIN:
            callees = [functions[c][1] if isinstance(c, int) and c in functions else
                       ('?' if isinstance(c, int) else c) for c in calls]
        else:
            callees = [c for c in (import_name(functions, c) for c in calls) if c]
        out[address] = digest(body + '|' + ' '.join(callees)) if callees else body
    return out


def import_name(functions, callee):
    """The import a call reaches, called by name or through its thunk; '' for any other callee."""
    if isinstance(callee, int):
        calls = functions[callee][2] if callee in functions and functions[callee][0] <= THUNK_MAX else ()
        callee = calls[0] if len(calls) == 1 and isinstance(calls[0], str) else ''
    return '' if HELPER.match(callee) else callee


def title_generated(title):
    for name in ('progress.json', 'pipeline.json'):
        g = (load(TITLES / title / name) or {}).get('generated')
        if g:
            return g
    return None


def scan_title(title, rescan=False):
    """A title's scan, cached; None when its generated code is not on this machine."""
    generated = title_generated(title)
    if not generated or not all(d.exists() for d in inventory.generated_dirs(generated)):
        return None
    files, modules = inventory.generated_files(generated, '*recomp*.cpp'), len(inventory.generated_dirs(generated))
    stamp = [CACHE_VERSION] + [(str(p), p.stat().st_mtime_ns) for p in files]
    cache = CACHE / f'{title}.pkl'
    if cache.exists() and not rescan:
        data = pickle.loads(cache.read_bytes())
        if data['stamp'] == stamp:
            return dict(data, modules=modules)
    functions, sites = scan_files(files)
    data = {'stamp': stamp, 'functions': functions, 'sites': dict(sites), 'keys': keys(functions)}
    CACHE.mkdir(parents=True, exist_ok=True)
    cache.write_bytes(pickle.dumps(data))
    return dict(data, modules=modules)


def ranges(title):
    """[(start, end, category, version)] of a title's library and middleware ranges."""
    out = []
    for m in (load(TITLES / title / 'modules.json') or {'modules': []})['modules']:
        if m['kind'] not in ('library', 'middleware'):
            continue
        cat = lp.category_of(m['name'], m['kind'])
        if cat == 'other middleware':
            cat = re.sub(r'\s*\(.*$', '', m['name']).strip()
        if cat:
            v = VERSION.search(m['name'])
            out.append((int(m['start'], 16), int(m['end'], 16), cat, v.group(1) if v else ''))
    return out


def where(rs, address):
    for lo, hi, cat, version in rs:
        if lo <= address < hi:
            return cat, version
    return None


def profile(title):
    """address -> {ms: own ms a second, calls: calls a second} from titles/<title>/hot_functions.csv."""
    path = TITLES / title / 'hot_functions.csv'
    out = {}
    if path.exists():
        with path.open(encoding='utf-8') as f:
            for row in csv.DictReader(f):
                out[int(row['address'], 16)] = {'ms': float(row.get('own_ms_per_s') or 0),
                                                'calls': float(row.get('calls_per_s') or 0)}
    return out


def inlined_list(title):
    """[(address, category, what)] from titles/<title>/library_inlined.json."""
    data = load(TITLES / title / 'library_inlined.json', {'functions': []})
    return [(int(e['address'], 16), e['library'], e.get('what', '')) for e in data['functions']]


def build(scans, populated, title_ranges, profiles, inlined, unranged=None):
    """The entries (a dict a function) of the populated titles' library functions, with every scanned title's
    addresses of the same functions. scans: {title: scan}; title_ranges: {title: ranges}; profiles: {title: profile};
    inlined: {title: [(address, category, what)]}; unranged takes (title, library) -> the addresses left out because the
    title has no range of that library."""
    ranged = defaultdict(lambda: defaultdict(list))  # (cat, key) -> title -> [address]
    versions = defaultdict(dict)
    for title, scan in scans.items():
        for address, key in scan['keys'].items():
            w = where(title_ranges.get(title, []), address)
            if w:
                ranged[(w[0], key)][title].append(address)
                versions[(w[0], key)].setdefault(title, w[1])
    by_key = defaultdict(set)
    for cat, key in ranged:
        by_key[key].add(cat)
    held = {title: {r[2] for r in title_ranges.get(title, [])} for title in scans}

    def links(title, cat, key):
        """A title's function outside its ranges can be the library's: the title has a range of that library, or the
        library is the XDK's and MATCH_TITLES titles or more range the function in it."""
        return cat in held[title] or cat in lp.CATEGORIES and len(ranged[(cat, key)]) >= MATCH_TITLES

    outside = {title: Counter(key for address, key in scan['keys'].items()
                              if not where(title_ranges.get(title, []), address)) for title, scan in scans.items()}
    entries = {}

    def entry(cat, key, scan):
        e = entries.get((cat, key))
        if e is None:
            e = entries[(cat, key)] = {'id': f'{slug(cat)}:{key}', 'name': '', 'library': cat, 'versions': {},
                                       'instructions': 0, 'titles': defaultdict(set), 'where': {}}
        return e

    for title, scan in scans.items():
        for address, key in scan['keys'].items():
            w = where(title_ranges.get(title, []), address)
            if w:
                cat, matched = w[0], False
            else:
                cats = by_key.get(key)
                if not cats or len(cats) != 1:
                    continue
                n = scan['functions'][address][0]
                if outside[title][key] > MATCH_COPIES:
                    continue
                if n < MATCH_MIN and (n < MATCH_SHORT or len(ranged[(next(iter(cats)), key)]) < MATCH_TITLES):
                    continue
                cat, matched = next(iter(cats)), True
                if not links(title, cat, key):
                    if unranged is not None:
                        unranged[(title, cat)].append(address)
                    continue
            if title not in populated and (cat, key) not in entries:
                continue
            e = entry(cat, key, scan)
            e['titles'][title].add(address)
            e['instructions'] = max(e['instructions'], scan['functions'][address][0])
            if matched:
                e['where'][title] = 'matched'
            if versions[(cat, key)].get(title):
                e['versions'][title] = versions[(cat, key)][title]
    # A second pass so that the other titles' copies of a populated entry are all found whatever the title order.
    for title, scan in scans.items():
        if title in populated:
            continue
        for address, key in scan['keys'].items():
            for cat in by_key.get(key, ()):
                e = entries.get((cat, key))
                if e is not None and title not in e['titles']:
                    if where(title_ranges.get(title, []), address) or (
                            scan['functions'][address][0] >= MATCH_MIN and outside[title][key] <= MATCH_COPIES and
                            links(title, cat, key)):
                        e['titles'][title].add(address)
                        if versions[(cat, key)].get(title):
                            e['versions'][title] = versions[(cat, key)][title]
    for title in populated:
        scan = scans[title]
        listed = {a: (cat, what) for a, cat, what in inlined.get(title, [])}
        taken = {a for e in entries.values() for a in e['titles'].get(title, ())}
        for address, (n, _, _, pm4, *_) in scan['functions'].items():
            if address in taken or where(title_ranges.get(title, []), address):
                continue
            if address in listed or pm4:
                cat, what = listed.get(address, ('D3D runtime', 'PM4 packets built in the title\'s code'))
                key = f'inline-{title}-{address:08X}'
                entries[(cat, key)] = {'id': f'{slug(cat)}:{key}', 'name': '', 'library': cat, 'versions': {},
                                       'instructions': n, 'titles': {title: {address}}, 'where': {title: 'inlined'},
                                       'inlined': True, 'what': what}

    def generic(cat, key, title, address):
        """The body does not tell the function from others: under MATCH_MIN instructions and ranged in two libraries, or
        under NAME_MIN with no proof beside it: no import called, no callee of MATCH_MIN instructions or more, and not
        one copy a module in the library's range of MATCH_TITLES titles or more."""
        functions = scans[title]['functions']
        _, _, calls, _, own = functions[address]
        if own >= MATCH_MIN:
            return False
        if len(by_key[key]) > 1:
            return True
        if own >= NAME_MIN or any(import_name(functions, c) or c in functions and functions[c][4] >= MATCH_MIN
                                  for c in calls):
            return False
        copies = ranged[(cat, key)]
        return len(copies) < MATCH_TITLES or any(
            len(v) > scans[t].get('modules', 1) or outside[t][key] > MATCH_COPIES for t, v in copies.items())

    out = []
    for (cat, key), e in entries.items():
        if not e.get('inlined'):
            title = next(iter(e['titles']))
            e['generic'] = generic(cat, key, title, next(iter(e['titles'][title])))
        e['titles'] = {t: [f'0x{a:08X}' for a in sorted(v)] for t, v in sorted(e['titles'].items())}
        e['sites'], e['measured'] = {}, {}
        for t, v in e['titles'].items():
            add_figures(e, t, v, figures(scans, profiles))
        out.append(e)
    return out


def figures(scans, profiles):
    """counts(title, address) -> (direct call sites, {ms, calls} or None), split_names' and add_figures'."""
    return lambda title, address: (scans[title]['sites'].get(address, 0), profiles.get(title, {}).get(address))


def names(seed):
    """(title, address) -> name, from the seed and the titles' name maps."""
    out = {}
    for f in seed:
        for t, a in f['titles'].items():
            out[(t, int(a, 16))] = f['name']
    for path in sorted(TITLES.glob('*/d3d_names.json')) + sorted(TITLES.glob('*/crt_names.json')) + sorted(
            TITLES.glob('*/decomp_names.json')):
        for a, v in load(path, {}).items():
            if a.startswith('0x'):
                out.setdefault((path.parent.name, int(a, 16)), v[0] if isinstance(v, list) else v)
    return out


def merge_named(entries):
    """Entries of one library with the same name become one: `<library>:<name>`, the hash keys in `variants`; so do the
    entries of one `<library>:<name>:unnamed` id (split_names)."""
    by_name, out = {}, []
    for e in entries:
        if not (e['name'] or e['id'].endswith(':unnamed')) or e.get('inlined'):
            out.append(e)
            continue
        key = (e['library'], e['name'] or e['id'])
        m = by_name.get(key)
        if m is None:
            m = by_name[key] = dict(e, titles={t: list(v) for t, v in e['titles'].items()},
                                    variants=sorted(set(e.get('variants') or [e['id']])))
            if e['name']:
                m['id'] = f'{slug(e["library"])}:{e["name"]}'
            for k in ('versions', 'where', 'sites', 'measured'):
                m[k] = dict(e.get(k) or {})
            out.append(m)
            continue
        m['variants'] = sorted(set(m['variants']) | set(e.get('variants') or [e['id']]))
        m['instructions'] = max(m['instructions'], e['instructions'])
        m['bound'] = m.get('bound') or e.get('bound')
        m['generic'] = m.get('generic') and e.get('generic')
        for t, v in e['titles'].items():
            m['titles'][t] = sorted(set(m['titles'].get(t, [])) | set(v))
        for k in ('versions', 'where'):
            for t, v in (e.get(k) or {}).items():
                m[k].setdefault(t, v)
        for t, v in (e.get('sites') or {}).items():
            m['sites'][t] = m['sites'].get(t, 0) + v
        for t, v in (e.get('measured') or {}).items():
            mm = m['measured'].setdefault(t, {})
            for k2, x in v.items():
                mm[k2] = round(mm.get(k2, 0) + x, 3)
    for m in by_name.values():
        if len(m['variants']) == 1 and m['variants'][0] == m['id']:
            del m['variants']
        m['titles'] = dict(sorted(m['titles'].items()))
    return out


def split_names(e, named, bound, counts=None):
    """The entry with its name, or its parts. A name given to one address is every copy's when it is the entry's only
    name and the body tells functions apart; when the body does not (`generic`), or its copies have several names, each
    name keeps the addresses it was given to and the other copies stay together without a name. counts(title, address)
    -> (sites, measured) shares a title's figures between the parts; without it a title divided between parts has none.
    Read back without --refresh, an entry's id is its name's: what loses the name takes `<id>:unnamed`, not that id."""
    unnamed = e['id'] + ':unnamed' if e['id'] == f'{slug(e["library"])}:{e.get("name")}' else e['id']
    copies = [(t, int(a, 16)) for t, v in e['titles'].items() for a in v]
    given = {c: named[c] for c in copies if c in named}
    if not given:
        given = {c: bound[c]['name'] for c in copies if c in bound and bound[c]['name']}
    if len(set(given.values())) <= 1 and (not e.get('generic') or len(given) in (0, len(copies))):
        e['name'] = next(iter(given.values()), '')
        if not e['name']:
            e['id'] = unnamed
        e['bound'] = any(c in bound for c in copies)
        return [e]
    parts = defaultdict(list)
    for c in copies:
        parts[given.get(c, '')].append(c)
    out = []
    for name, own in sorted(parts.items()):
        titles = defaultdict(list)
        for t, a in own:
            titles[t].append(f'0x{a:08X}')
        part = dict(e, name=name, titles=dict(titles), bound=any(c in bound for c in own))
        if not name:
            part['id'] = unnamed
        for k in ('versions', 'where', 'sites', 'measured'):
            part[k] = {t: v for t, v in (e.get(k) or {}).items() if t in titles}
        for t in titles:
            if len(titles[t]) == len(e['titles'][t]):
                continue
            part['sites'].pop(t, None)
            part['measured'].pop(t, None)
            if counts:
                add_figures(part, t, titles[t], counts)
        out.append(part)
    return out


def add_figures(e, title, addresses, counts):
    """A title's direct call sites and measured time of these addresses, summed into the entry."""
    figures = [counts(title, int(a, 16)) for a in addresses]
    sites = sum(s for s, _ in figures)
    if sites:
        e['sites'][title] = sites
    found = [m for _, m in figures if m]
    if found:
        m = {'ms': round(sum(x['ms'] for x in found), 3), 'calls': round(sum(x['calls'] for x in found), 1)}
        e['measured'][title] = {k: v for k, v in m.items() if v}


def join(entries, counts=None):
    """Each entry's name and status, read anew from the seed, the name maps, the bound functions and the proofs; the
    entries of one name merged. counts: split_names'."""
    seed = load(ROOT / 'db' / 'xdk_seed.json', {'functions': []})['functions']
    named = names(seed)
    native = set(load(NATIVE, {'xdk': []}).get('xdk', []))
    snapshot = load(ROOT / 'db' / 'library_progress.json', {'titles': {}})
    bound = {(t, int(b['address'], 16)): b for t, s in snapshot['titles'].items() for b in s.get('bound', [])}
    index = lp.perf_index()
    aliases = {f['name']: f.get('perf') for f in seed}
    entries = [part for e in entries for part in split_names(e, named, bound, counts)]
    entries = merge_named(entries)
    for e in entries:
        if not e.pop('bound', False) and e['name'] not in native:
            e['status'] = 'not ported'
            continue
        verdict = lp.proof(lp.perf_rows(e['name'], aliases.get(e['name']), index)) if e['name'] else 'unmeasured'
        e['status'] = verdict if verdict in ('100x', 'limit') else 'native'
    return entries


def rank_key(e, title):
    m = e.get('measured', {}).get(title, {})
    return (-(m.get('ms') or 0), -(m.get('calls') or 0), -e.get('sites', {}).get(title, 0), e['id'])


FIELDS = ('id', 'name', 'library', 'status', 'generic', 'variants', 'versions', 'instructions', 'titles', 'where', 'inlined', 'what', 'sites',
          'measured')


def dump(library, entries, populated):
    lines = ['{', ' "_comment": ' + json.dumps(
        f'{library} functions of the titles {", ".join(populated)}, one entry a function shared by every title that '
        'has the same code (tools/library_inventory.py: identity, rank and status rules). titles: the addresses; '
        'where: matched (outside the title\'s ranges, the same code as a ranged one) or inlined (library code in a '
        'title function); sites: direct call sites in the title\'s code; measured: the title\'s profile (ms: own ms a '
        'second, calls: calls a second).') + ',',
             f' "library": {json.dumps(library)},', ' "functions": [']
    for i, e in enumerate(entries):
        row = {k: e[k] for k in FIELDS if e.get(k) not in (None, '', {}, False) or k in ('name', 'status')}
        lines.append('  ' + json.dumps(row, ensure_ascii=False) + (',' if i < len(entries) - 1 else ''))
    lines += [' ]', '}', '']
    return '\n'.join(lines)


def summary(entries, populated):
    """index.json's per-library rows: entries, shared, by status, and each populated title's count and rank."""
    libs = defaultdict(lambda: {'entries': 0, 'shared': 0, 'inlined': 0, 'status': Counter(), 'titles': Counter(),
                                'by_title': defaultdict(Counter)})
    for e in entries:
        s = libs[e['library']]
        s['entries'] += 1
        s['shared'] += len(e['titles']) > 1
        s['inlined'] += bool(e.get('inlined'))
        s['status'][e['status']] += 1
        for t in e['titles']:
            s['titles'][t] += 1
        for t in populated:
            if t in e['titles']:
                c = s['by_title'][t]
                c['functions'] += len(e['titles'][t])
                c['entries'] += 1
                c['sites'] += e.get('sites', {}).get(t, 0)
                c['ms'] += e.get('measured', {}).get(t, {}).get('ms', 0)
    out = {}
    for lib in sorted(libs, key=lambda k: (list(SLUGS).index(k) if k in SLUGS else len(SLUGS), k)):
        s = libs[lib]
        out[lib] = {'file': f'db/libs/{slug(lib)}.json', 'entries': s['entries'], 'shared': s['shared'],
                    'inlined': s['inlined'], 'status': {k: s['status'][k] for k in STATUSES},
                    'titles': dict(sorted(s['titles'].items())),
                    'by_title': {t: {k: round(v, 3) if k == 'ms' else v for k, v in c.items()}
                                 for t, c in s['by_title'].items()}}
    return out


def write(entries, populated):
    LIBS.mkdir(parents=True, exist_ok=True)
    first = populated[0]
    by_lib = defaultdict(list)
    for e in entries:
        by_lib[e['library']].append(e)
    for old in LIBS.glob('*.json'):
        if old.name != 'index.json':
            old.unlink()
    for lib, es in by_lib.items():
        es.sort(key=lambda e: (min((int(a, 16) for a in e['titles'].get(first, [])), default=1 << 33), e['id']))
        (LIBS / f'{slug(lib)}.json').write_text(dump(lib, es, populated), encoding='utf-8')
    index = {'_comment': 'Library functions in the database, by library: entries (one a function, shared by every title '
                         'with the same code), shared (in two titles or more), inlined, status, the titles that have '
                         'them and, for each populated title, its functions, entries, direct call sites and measured '
                         'own ms a second. Made by tools/library_inventory.py.',
             'populated': populated, 'libraries': summary(entries, populated)}
    lines = ['{', f' "_comment": {json.dumps(index["_comment"])},', f' "populated": {json.dumps(populated)},',
             ' "libraries": {']
    items = list(index['libraries'].items())
    for i, (lib, s) in enumerate(items):
        lines.append(f'  {json.dumps(lib)}: {json.dumps(s)}' + (',' if i < len(items) - 1 else ''))
    lines += [' }', '}', '']
    (LIBS / 'index.json').write_text('\n'.join(lines), encoding='utf-8')


def read_all():
    """Every entry of db/libs and the populated titles."""
    index = load(LIBS / 'index.json', {'populated': [], 'libraries': {}})
    entries = []
    for lib, s in index['libraries'].items():
        entries += load(ROOT / s['file'], {'functions': []})['functions']
    return entries, index['populated']


def ranking(title, entries=None, top=None):
    """A populated title's entries, measured first (own ms a second, then calls a second), then by direct call sites."""
    entries = entries if entries is not None else read_all()[0]
    rows = [e for e in entries if title in e['titles']]
    rows.sort(key=lambda e: rank_key(e, title))
    return rows[:top] if top else rows


CAVEATS = [
    'Identity: names come from db/xdk_seed.json and the titles\' name maps; entries of one library with one name are '
    'merged, so a function whose copies differ between SDKs (struct layouts) is one entry with its hashes in '
    '`variants`. A jump-only wrapper shares its target\'s key (atoi into _atoi64).',
    f'"matched outside ranges": the same code as a function in one library\'s range in other titles, {MATCH_MIN} '
    f'instructions or more ({MATCH_SHORT} or more when {MATCH_TITLES} titles range it), and at most {MATCH_COPIES} '
    'copies outside the title\'s ranges (code repeated more often is generic code, not a library function).',
    'Static sites count direct calls only: virtual calls (Havok) and functions reached through tables (Lua C '
    'functions) have none.',
    'Measured: the title\'s titles/<title>/hot_functions.csv (own ms a second, calls a second where counted).',
]


def queue(title, entries, top=50):
    """db/libs/QUEUE-<title>.md: a populated title's library functions by library, the other titles that share them
    and its first `top` functions not ported yet."""
    rows = [e for e in entries if title in e['titles']]
    libs = defaultdict(lambda: {'functions': 0, 'entries': 0, 'shared': 0, 'status': Counter(), 'sites': 0,
                                'ms': 0.0, 'others': Counter()})
    for e in rows:
        s = libs[e['library']]
        s['functions'] += len(e['titles'][title])
        s['entries'] += 1
        s['shared'] += len(e['titles']) > 1
        s['status'][e['status']] += 1
        s['sites'] += e.get('sites', {}).get(title, 0)
        s['ms'] += e.get('measured', {}).get(title, {}).get('ms', 0)
        for t in e['titles']:
            if t != title:
                s['others'][t] += 1
    order = sorted(libs, key=lambda k: (list(SLUGS).index(k) if k in SLUGS else len(SLUGS), k))
    out = [f'# {title}: library functions, inventory and porting queue', '',
           'Generated by tools/library_inventory.py from db/libs/*.json; do not edit.', '',
           '## Per library', '',
           '| library | functions | DB entries | shared with another title | ' + ' | '.join(STATUSES) +
           ' | static sites | measured ms/s |', '|---|' + '---:|' * (5 + len(STATUSES))]
    for lib in order:
        s = libs[lib]
        out.append(f'| {lib} | {s["functions"]:,} | {s["entries"]:,} | {s["shared"]:,} | ' +
                   ' | '.join(f'{s["status"][k]:,}' for k in STATUSES) + f' | {s["sites"]:,} | {s["ms"]:.1f} |')
    out += ['', '## Titles sharing each library (entries also present in the title)', '']
    for lib in order:
        others = libs[lib]['others']
        out.append(f'- {lib}: ' + (', '.join(f'{t} {n:,}' for t, n in sorted(others.items())) or '-'))
    out += ['', f'## First {top} library functions not ported (measured own ms/s first, then static call sites)', '',
            '| # | library | name or id | address | instr | rank source | other titles |',
            '|---:|---|---|---|---:|---|---|']
    queued = [e for e in ranking(title, rows) if e['status'] == 'not ported'][:top]
    for i, e in enumerate(queued, 1):
        m = e.get('measured', {}).get(title, {})
        source = (f'{m["ms"]:.1f} ms/s (profile)' if m.get('ms') else f'{m["calls"]:,.0f} calls/s (profile)'
                  if m.get('calls') else f'{e.get("sites", {}).get(title, 0):,} static sites')
        label = e['name'] or e['id']
        where = e.get('where', {}).get(title)
        if where == 'matched':
            label += ' (matched outside ranges)'
        elif where == 'inlined':
            label += ' (inlined)'
        others = ', '.join(t for t in e['titles'] if t != title) or '-'
        out.append(f'| {i} | {e["library"]} | {label} | {", ".join(e["titles"][title])} | {e["instructions"]} | '
                   f'{source} | {others} |')
    unranged = [lib for lib in order if all(e.get('where', {}).get(title) for e in rows if e['library'] == lib)]
    caveats = CAVEATS + ([f'Matched only, no range of the title holds them: {", ".join(unranged)}. Generic code identical '
                          'to those libraries\' ranges in other titles can land here; check the functions before '
                          'porting them as that library.'] if unranged else [])
    out += ['', '## Caveats', ''] + [f'- {c}' for c in caveats] + ['']
    return '\n'.join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--refresh', action='store_true', help='read the titles\' generated code again (this machine)')
    parser.add_argument('--title', action='append', help='the titles whose library functions are entered')
    parser.add_argument('--rescan', action='store_true', help='ignore the scan cache')
    args = parser.parse_args()
    if args.refresh:
        populated = args.title or load(LIBS / 'index.json', {'populated': []})['populated']
        if not populated:
            parser.error('--title: no populated title yet')
        all_titles = sorted(p.name for p in TITLES.iterdir() if (p / 'modules.json').exists())
        scans = {}
        for t in all_titles:
            s = scan_title(t, args.rescan)
            if s is not None:
                scans[t] = s
                print(f'{t}: {len(s["functions"]):,} functions scanned')
        missing = [t for t in populated if t not in scans]
        if missing:
            sys.exit(f'no generated code on this machine for {", ".join(missing)}')
        profiles = {t: profile(t) for t in scans}
        unranged = defaultdict(list)
        entries = build(scans, populated, {t: ranges(t) for t in scans}, profiles,
                        {t: inlined_list(t) for t in populated}, unranged)
        for (t, lib), found in sorted(unranged.items()):
            print(f"{t}: {len(found)} matches of {lib}, a library it has no range of, not entered: " +
                  " ".join(f"{a:08X}" for a in sorted(found)))
        counts = figures(scans, profiles)
    else:
        (entries, populated), counts = read_all(), None
    entries = join(entries, counts)
    write(entries, populated)
    for old in LIBS.glob('QUEUE-*.md'):
        old.unlink()
    for t in populated:
        (LIBS / f'QUEUE-{t}.md').write_text(queue(t, entries), encoding='utf-8')
    for lib, s in load(LIBS / 'index.json')['libraries'].items():
        print(f'{lib}: {s["entries"]:,} entries, {s["shared"]:,} shared; ' +
              ', '.join(f'{k} {v}' for k, v in s['status'].items() if v) + '; ' +
              ', '.join(f'{t} {c["functions"]:,}' for t, c in s['by_title'].items()))


if __name__ == '__main__':
    main()
