#!/usr/bin/env python3
"""Library functions of every title: in the title, bound to Any360's native, and its proof (100x or limit).

A title's statically linked XDK libraries (D3D runtime, CRT, XAPI, audio, D3DX / XGraphics, Xbox Live, libpng /
zlib) are replaced function by function with Any360's natives (docs/NATIVE_FUNCTIONS.md). For each title this
counts, by category:
- total: the title's functions inside its library ranges (titles/<title>/modules.json, kind library);
- bound: those the title's port binds to a native of Any360 (its sources, as tools/title_progress.py reads them, and
  the binding files its build writes from Any360's generators, out/build/<title>_xdk_*.cpp and _xapi_*.cpp), but
  not those whose kind runs the title's own code (TITLE_CODE: the D3D render and sampler state getters);
  title_local: those it binds to its own decompiled copy (`decomp::`), which Any360's shared native is to replace
  (docs/DESIGN.md: a library is not decompiled per title), counted apart and not as bound;
- 100x / limit / open / unmeasured: the bound functions by their proof in docs/perf/functions.json
  (docs/perf/README.md): `100x` when every measure of the function is 100x its original or faster, `limit` when
  every measure is 100x or sits at its archived theoretical limit, `open` otherwise, `unmeasured` when the function
  has no row (an unnamed bound function has none).

A bound function's name comes from db/xdk_seed.json (the address each title has it at), then
titles/<title>/d3d_names.json and crt_names.json. Its perf rows are those named like it, or named by the seed
entry's `perf` list when the benchmark calls it otherwise.

The title repositories are only on the machine that builds them: --refresh reads them (read only) and writes the
snapshot db/library_progress.json, with each repository's commit. Without --refresh the snapshot is read again and
the proofs joined anew, so a new proof moves the table on any machine. Both then write db/platform_functions.json's
counts for the titles in the snapshot.

  python -I tools/library_progress.py [--refresh] [--title <name> ...]
"""
import argparse
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
DB = ROOT / 'db'
TITLES = ROOT / 'titles'
SNAPSHOT = DB / 'library_progress.json'
PLATFORM = DB / 'platform_functions.json'
PERF = ROOT / 'docs' / 'perf' / 'functions.json'

CATEGORIES = ['D3D runtime', 'D3DX / XGraphics', 'CRT', 'XAPI', 'audio (XAudio, XMA)',
              'Xbox Live and voice (XOnline, XHV)', 'libpng / zlib', 'kernel import thunks']
MIDDLEWARE = ['Lua', 'Havok', 'Bink', 'CRI', 'Boost', 'FMOD', 'PhysX', 'other middleware']
PROOFS = ['100x', 'limit', 'open', 'unmeasured']
LIMIT_WORDS = ('limit', 'at limit')
ABOUT = ("Xbox platform functions each title imports or links (system calls, XDK D3D runtime, D3DX/XGraphics, CRT, "
         "XAPI, audio, Xbox Live, libpng/zlib, import thunks), not the game's own code nor its middleware. counts: "
         "[in the title, ported]; the library categories are written by tools/library_progress.py from "
         "db/library_progress.json (total: the title's functions in its library ranges; ported: bound to a native of "
         "Any360 in the title's port; counted / repo: the day and the title repository's commit read), the system "
         "calls by hand. proofs: the ported functions by their proof in docs/perf/functions.json (100x, limit, open, "
         "unmeasured; the rule in tools/library_progress.py). ready = native in Any360, not bound in that title yet; "
         "covered = native in Any360 inside a parent the title binds natively (run only when that parent declines), "
         "counted apart; pacing = native, held back while the owner of frame pacing (owner) works on it; not_worth = "
         "native, checked, measured without a gain (why: the measure and its archive), bound in no title; estimated = "
         "library ranges found by landmarks matched against other titles (no modules.json yet), +-10-20%. middleware: the "
         "title's functions in its third-party middleware ranges (Lua, Havok, Bink, CRI ...; zlib and libpng count as "
         "libpng / zlib above), by middleware, apart from the platform counts.")


def category_of(module, kind='library'):
    """The category of a library or middleware range, from its name in modules.json: a platform category
    (CATEGORIES), a middleware one (MIDDLEWARE) or None (the title's own code)."""
    m = module.lower()
    if re.search(r'\blua\b', m):
        return 'Lua'
    if 'havok' in m:
        return 'Havok'
    if 'bink' in m:
        return 'Bink'
    if re.search(r'\bcri\b|criware', m):
        return 'CRI'
    if 'boost' in m:
        return 'Boost'
    if 'fmod' in m:
        return 'FMOD'
    if 'physx' in m:
        return 'PhysX'
    if 'd3dx' in m or 'xgraphics' in m or 'shader compiler' in m:
        return 'D3DX / XGraphics'
    if 'd3d' in m:
        return 'D3D runtime'
    if 'xonline' in m or 'xbox live' in m or 'xhv' in m:
        return 'Xbox Live and voice (XOnline, XHV)'
    if 'audio' in m or 'xaudio' in m or 'xma' in m or 'xact' in m:
        return 'audio (XAudio, XMA)'
    if 'xapi' in m:
        return 'XAPI'
    if 'runtime (crt)' in m or m.startswith('crt') or 'c runtime' in m:
        return 'CRT'
    if 'png' in m or 'zlib' in m:
        return 'libpng / zlib'
    if 'import thunk' in m:
        return 'kernel import thunks'
    return 'other middleware' if kind == 'middleware' else None


def load(path, default=None):
    return json.loads(path.read_text(encoding='utf-8')) if path.exists() else default


def norm(name):
    return re.sub(r'[^a-z0-9]', '', name.lower())


def perf_index():
    """normalised function name -> its rows in docs/perf/functions.json; a benchmark's variants ("Clear (records)",
    "Clear (PM4)") are also found under the name without the variant, the PM4 ones left out (docs/D3D.md: no PM4)."""
    rows = defaultdict(list)
    for r in load(PERF, []):
        name = r['function']
        rows[norm(name)].append(r)
        base = re.sub(r'\s*\([^)]*\)$', '', name)
        if base != name and '(PM4)' not in name:
            rows['~' + norm(base)].append(r)
    return rows


def candidates(name):
    """The names a benchmark may give the function `name`: itself, without its class prefix, as a field case."""
    out = [name]
    for prefix in ('D3DDevice_', 'D3D_', 'D3DResource_', 'D3DQuery_', 'D3D ', 'Xapi', 'XAudio ', 'zlib '):
        if name.startswith(prefix):
            out.append(name[len(prefix):])
    if name.startswith('D3DDevice_'):
        out.append('Field_' + name[len('D3DDevice_'):])
    if name.startswith('D3D_'):
        out.append('Field_' + name)
    return out


def perf_rows(name, aliases, index):
    for n in (aliases or []) + candidates(name):
        rows = index.get(norm(n)) or index.get('~' + norm(n))
        if rows:
            return rows
    return []


def row_verdict(r):
    limit = (r.get('limit') or '').strip()
    if (r.get('speed') or 0) >= 100 or limit == '100x':
        return '100x'
    if limit.startswith(LIMIT_WORDS):
        return 'limit'
    return 'open'


def proof(rows):
    """100x / limit / open / unmeasured for a function's perf rows (the rule in the module's docstring)."""
    if not rows:
        return 'unmeasured'
    verdicts = {row_verdict(r) for r in rows}
    if verdicts == {'100x'}:
        return '100x'
    if 'open' not in verdicts:
        return 'limit'
    return 'open'


def names_by_address(title, seed):
    """address (int) -> name, from the seed first, then the title's own name maps."""
    names = {}
    for f in seed:
        a = f['titles'].get(title)
        if a:
            names[int(a, 16)] = f['name']
    for file in ('d3d_names.json', 'crt_names.json'):
        for a, v in load(TITLES / title / file, {}).items():
            if a.startswith('0x'):
                names.setdefault(int(a, 16), v[0] if isinstance(v, list) else v)
    return names


def repo_commit(path):
    try:
        return subprocess.run(['git', '-C', str(path), 'log', '-1', '--format=%h %cs'], capture_output=True,
                              text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ''


def build_bindings(cfg):
    """address -> {handler, file} of the bindings a title's build writes from Any360's generators (tools/xdk_crt.py,
    tools/xapi_fibers.py: `<repo>/out/build/<title>_xdk_*.cpp`, `<title>_xapi_*.cpp`), which its sources only include."""
    import inventory
    bound = {}
    for src in cfg.get('port_src', []):
        build = Path(src).parent / 'out' / 'build'
        for path in sorted(build.glob('*_xdk_*.cpp')) + sorted(build.glob('*_xapi_*.cpp')) if build.exists() else []:
            for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
                m = inventory.BIND.search(line)
                if m and m.group('handler'):
                    name = line.split('//', 1)[1].strip() if '//' in line else m.group('handler')
                    bound.setdefault(int(m.group('address'), 16),
                                     {'handler': m.group('handler'), 'file': path.name, 'name': name})
    return bound


# A binding whose kind runs the title's own code (any360/host/xdk_natives.h: kTitleCode, the D3D render and sampler
# state getters): the function is not bound to a native.
TITLE_CODE = re.compile(r'\(\s*(?:sub_|0x)?(?P<address>[0-9A-Fa-f]{8})\b[^\n]*?D3dState<[^\n]*?'
                        r'(?:d3d_fields::kGet\w+>>|GetRenderState<[\w:]*D3dRenderStateRead::k\w+>>)')


def title_code_bindings(cfg):
    """Addresses the port binds to a kind that runs the title's own code (TITLE_CODE)."""
    found = set()
    for src in cfg.get('port_src', []):
        for path in sorted(Path(src).rglob('*')) if Path(src).exists() else []:
            if path.suffix in ('.cpp', '.h', '.inc', '.hpp'):
                for m in TITLE_CODE.finditer(path.read_text(encoding='utf-8', errors='replace')):
                    found.add(int(m.group('address'), 16))
    return found


def title_local(row):
    """A function the port binds to its own decompiled copy, not to a native of Any360."""
    return row['handler'].startswith('decomp::') or '/decomp/' in '/' + row['file'].replace('\\', '/')


def refresh_title(title, seed):
    """{category: {total, bound}} and the bound functions of one title, read from its port (None: not on disk)."""
    import title_progress  # its readers of the generated code and the port's bindings
    cfg = load(TITLES / title / 'progress.json')
    if not cfg or not (TITLES / title / 'modules.json').exists():
        return None
    generated = cfg['generated'] if isinstance(cfg['generated'], list) else [cfg['generated']]
    if not all(Path(g).exists() for g in generated):
        return None
    rows = title_progress.functions(cfg, title)
    generated_bound = build_bindings(cfg)
    title_code = title_code_bindings(cfg)
    for r in rows:
        b = generated_bound.get(int(r['address'], 16))
        if b and r['state'] != 'native':
            r['state'], r['handler'], r['file'] = 'native', b['handler'], b['file']
        if r['state'] == 'native' and int(r['address'], 16) in title_code:
            r['state'] = 'title_code'
    names = names_by_address(title, seed)
    for a, b in generated_bound.items():
        if b['name']:
            names.setdefault(a, b['name'])
    counts = defaultdict(Counter)
    middleware = Counter()
    bound = []
    for r in rows:
        if r['kind'] not in ('library', 'middleware'):
            continue
        cat = category_of(r['module'], r['kind'])
        if cat in MIDDLEWARE:
            middleware[cat] += 1
            continue
        if not cat:
            continue
        counts[cat]['total'] += 1
        if r['state'] == 'native' and title_local(r):
            counts[cat]['title_local'] += 1
        elif r['state'] == 'native':
            counts[cat]['bound'] += 1
            a = int(r['address'], 16)
            bound.append({'address': f'0x{a:08X}', 'category': cat, 'name': names.get(a, ''),
                          'handler': r['handler']})
        elif r['state'] == 'verified':
            counts[cat]['verified'] += 1
    port = Path(cfg['port_src'][0]) if cfg.get('port_src') else None
    return {'repo': repo_commit(port) if port else '',
            'counts': {c: dict(counts[c]) for c in CATEGORIES if c in counts},
            'middleware': {c: middleware[c] for c in MIDDLEWARE if middleware[c]},
            'bound': bound}


def join(snapshot, seed):
    """Each title's categories with the bound functions' proofs counted, from the snapshot and today's perf index."""
    index = perf_index()
    aliases = {f['name']: f.get('perf') for f in seed}
    out = {}
    for title, t in snapshot['titles'].items():
        cats = {}
        for cat, c in t['counts'].items():
            cats[cat] = {'total': c.get('total', 0), 'bound': c.get('bound', 0), 'verified': c.get('verified', 0),
                         'title_local': c.get('title_local', 0),
                         **{p: 0 for p in PROOFS}}
        for b in t['bound']:
            b['proof'] = proof(perf_rows(b['name'], aliases.get(b['name']), index)) if b['name'] else 'unmeasured'
            cats[b['category']][b['proof']] += 1
        out[title] = cats
    return out


def write_platform(joined, snapshot):
    """db/platform_functions.json's counts for the titles in the snapshot: [total, bound] and the proofs."""
    data = load(PLATFORM)
    data['date'] = max(t['date'] for t in snapshot['titles'].values())
    data['about'] = ABOUT
    for title, cats in joined.items():
        t = data['titles'].setdefault(title, {'estimated': False, 'counts': {}})
        counts = t['counts']
        for cat, c in cats.items():
            counts[cat] = [c['total'], c['bound']]
        t['proofs'] = {cat: {p: c[p] for p in PROOFS if c[p]} for cat, c in cats.items() if c['bound']}
        t['middleware'] = snapshot['titles'][title].get('middleware', {})
        t['counted'] = snapshot['titles'][title]['date']
        t['repo'] = snapshot['titles'][title]['repo']
    PLATFORM.write_text(dump_platform(data), encoding='utf-8')


def dump_platform(data):
    """platform_functions.json as it is kept: a category's pair or a list a line each, readable in a diff."""
    lines = ['{']
    data['middleware_categories'] = MIDDLEWARE
    for key in ('date', 'about', 'categories', 'middleware_categories'):
        lines.append(f'  {json.dumps(key)}: {json.dumps(data[key], ensure_ascii=False)},')
    lines.append('  "titles": {')
    titles = list(data['titles'].items())
    for i, (name, t) in enumerate(titles):
        lines.append(f'    {json.dumps(name)}: {{')
        items = list(t.items())
        for j, (k, v) in enumerate(items):
            end = ',' if j < len(items) - 1 else ''
            if k == 'counts':
                lines.append('      "counts": {')
                cs = list(v.items())
                for n, (cat, pair) in enumerate(cs):
                    lines.append(f'        {json.dumps(cat)}: {json.dumps(pair)}{"," if n < len(cs) - 1 else ""}')
                lines.append('      }' + end)
            elif isinstance(v, list) and v and isinstance(v[0], dict):
                lines.append(f'      {json.dumps(k)}: [')
                lines += [f'        {json.dumps(e, ensure_ascii=False)}{"," if n < len(v) - 1 else ""}'
                          for n, e in enumerate(v)]
                lines.append('      ]' + end)
            else:
                lines.append(f'      {json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}{end}')
        lines.append('    }' + (',' if i < len(titles) - 1 else ''))
    lines += ['  }', '}', '']
    return '\n'.join(lines)


def dump_snapshot(snapshot):
    """The snapshot with one bound function a line."""
    lines = ['{', f' "_comment": {json.dumps(snapshot["_comment"])},', ' "titles": {']
    titles = list(snapshot['titles'].items())
    for i, (name, t) in enumerate(titles):
        lines.append(f'  {json.dumps(name)}: {{')
        lines.append(f'   "date": {json.dumps(t["date"])}, "repo": {json.dumps(t["repo"])},')
        lines.append(f'   "counts": {json.dumps(t["counts"])},')
        lines.append(f'   "middleware": {json.dumps(t.get("middleware", {}))},')
        lines.append('   "bound": [')
        for j, b in enumerate(t['bound']):
            lines.append('    ' + json.dumps({k: b[k] for k in ('address', 'category', 'name', 'handler')})
                         + (',' if j < len(t['bound']) - 1 else ''))
        lines.append('   ]')
        lines.append('  }' + (',' if i < len(titles) - 1 else ''))
    lines += [' }', '}', '']
    return '\n'.join(lines)


def table(joined=None):
    """Markdown rows of the ROADMAP table: bound / total per category and title, then the proofs."""
    data = load(PLATFORM)
    titles = data['titles']
    names = list(titles)
    md = ['| category | ' + ' | '.join(f'{n}{" ~" if titles[n].get("estimated") else ""}' for n in names) + ' |',
          '|---|' + '---:|' * len(names)]
    totals = {n: [0, 0] for n in names}
    proofs = {n: Counter() for n in names}
    for category in data['categories']:
        cells = []
        for n in names:
            pair = titles[n]['counts'].get(category)
            if not pair:
                cells.append('-')
                continue
            totals[n][0] += pair[0]
            totals[n][1] += pair[1]
            p = titles[n].get('proofs', {}).get(category, {})
            proofs[n].update(p)
            mark = f' ({", ".join(f"{p[k]} {k}" for k in ("100x", "limit") if p.get(k))})' if p.get('100x') or p.get('limit') else ''
            cells.append(f'{pair[1]:,} / {pair[0]:,}{mark}')
        md.append(f'| {category} | ' + ' | '.join(cells) + ' |')
    md.append('| **all** | ' + ' | '.join(f'**{t[1]:,} / {t[0]:,} ({100 * t[1] / t[0]:.1f}%)**' if t[0] else '-'
                                           for t in (totals[n] for n in names)) + ' |')
    md.append('| bound, proof 100x / limit / open / unmeasured | ' + ' | '.join(
        ' / '.join(str(proofs[n].get(p, 0)) for p in PROOFS) if 'proofs' in titles[n] else '-' for n in names) + ' |')
    md.append('| covered by a bound parent | ' + ' | '.join(f'{len(titles[n].get("covered", []))}' for n in names) + ' |')
    return md


def middleware_table():
    """Markdown rows: each title's functions in its middleware ranges, by middleware (db/platform_functions.json)."""
    data = load(PLATFORM)
    titles = {n: t.get('middleware', {}) for n, t in data['titles'].items()}
    names = [n for n, m in titles.items() if m]
    cats = [c for c in data.get('middleware_categories', MIDDLEWARE) if any(c in titles[n] for n in names)]
    md = ['| middleware | ' + ' | '.join(names) + ' | titles |', '|---|' + '---:|' * (len(names) + 1)]
    for c in cats:
        md.append(f'| {c} | ' + ' | '.join(f'{titles[n][c]:,}' if c in titles[n] else '-' for n in names)
                  + f' | {sum(1 for n in names if c in titles[n])} |')
    return md


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--refresh', action='store_true', help='read the title repositories again (this machine)')
    parser.add_argument('--title', action='append', help='refresh only these titles')
    args = parser.parse_args()
    seed = load(DB / 'xdk_seed.json', {'functions': []})['functions']
    snapshot = load(SNAPSHOT) or {'_comment': '', 'titles': {}}
    snapshot['_comment'] = ('Library functions of each title, by category: total (in its library ranges), bound '
                            '(native in its port), verified, and the bound functions. Made by '
                            'tools/library_progress.py --refresh from the title repositories (repo: the commit read).')
    if args.refresh:
        wanted = args.title or sorted(p.parent.name for p in TITLES.glob('*/progress.json'))
        for title in wanted:
            t = refresh_title(title, seed)
            if t is None or not t['counts']:
                print(f'{title}: no library range on disk (generated code or modules.json), kept as it was')
                continue
            t['date'] = date.today().isoformat()
            snapshot['titles'][title] = t
            print(f'{title}: ' + ', '.join(f'{c} {v.get("bound", 0)}/{v["total"]}' for c, v in t['counts'].items()))
        snapshot['titles'] = dict(sorted(snapshot['titles'].items()))
        SNAPSHOT.write_text(dump_snapshot(snapshot), encoding='utf-8')
    joined = join(snapshot, seed)
    write_platform(joined, snapshot)
    for title, cats in joined.items():
        p = Counter()
        for c in cats.values():
            p.update({k: c[k] for k in PROOFS})
        print(f'{title}: bound {sum(c["bound"] for c in cats.values())} of {sum(c["total"] for c in cats.values())}; '
              + ', '.join(f'{k} {p[k]}' for k in PROOFS))


if __name__ == '__main__':
    main()
