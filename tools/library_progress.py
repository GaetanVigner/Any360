#!/usr/bin/env python3
"""Library functions of every title: in the title, bound to Any360's native, and its proof (100x or limit).

A title's statically linked XDK libraries (D3D runtime, CRT, XAPI, audio, D3DX / XGraphics, Xbox Live, libpng /
zlib) are replaced function by function with Any360's natives (docs/NATIVE_FUNCTIONS.md). For each title this
counts, by category:
- total: the title's functions inside its library ranges (titles/<title>/modules.json, kind library);
- bound: those the title's port binds to a native of Any360 on its published branch (origin/main, or the
  progress.json's port_ref), read through git without touching its checkout: its sources' bind lines (inventory.BIND,
  one-native macros such as ANY360_XDK_BIND_XAUDIO_MIX included, those of an #if branch that no build of the port
  compiles left out: tools/compiled_code.py) and the bindings Any360's generators write at build
  time for each generator call its CMake files make (GENERATORS, run here on its generated folder), but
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

The title repositories are only on the machine that builds them: --refresh reads their published branch (read
only, no fetch: the ref as this machine has it) and writes the snapshot db/library_progress.json, with the commit
read and its ref. Without --refresh the snapshot is read again and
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
from compiled_code import compiled, undefined_macros  # noqa: E402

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
         "unmeasured; the rule in tools/library_progress.py). ready = native in Any360 with a bind line, its address "
         "known in the title, not bound there, not measured slower or found wrong there (made by "
         "tools/library_progress.py from db/natives.json and the snapshot; proven: a proof in that title on the "
         "native's code as it is, else a verify run is needed); ready_left_out = the natives not listed, by reason "
         "(no_address: not linked or not recognised yet; not_recorded: an address outside the platform library ranges, "
         "whose binds the snapshot does not hold); "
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
        if r.get('limit') == 'retired':
            continue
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


PORT_REF = 'origin/main'  # a port's published branch, unless its titles/<title>/progress.json names another
SOURCES = ('.cpp', '.h', '.inc', '.hpp')


def git(repo, *args, data=None):
    return subprocess.run(['git', '-C', str(repo), *args], input=data, capture_output=True, check=True).stdout


def published(cfg):
    """The port's published tree, read through git without touching its checkout: {'ref', 'commit', 'src':
    [(path under port_src, text without the code no build compiles)], 'cmake': [(path, text)]} (CMakeLists.txt and *.cmake of the repository), or None
    when the repository or the ref is not on this machine."""
    srcs = [Path(s) for s in cfg.get('port_src', [])]
    if not srcs or not srcs[0].exists():
        return None
    ref = cfg.get('port_ref', PORT_REF)
    try:
        top = Path(git(srcs[0], 'rev-parse', '--show-toplevel').decode().strip())
        commit = git(top, 'log', '-1', '--format=%h %cs', ref, '--').decode().strip()
        names = [n for n in git(top, 'ls-tree', '-r', '-z', '--name-only', ref).decode('utf-8', 'replace').split('\0') if n]
    except (OSError, subprocess.CalledProcessError):
        return None
    prefixes = []
    for src in srcs:
        try:
            prefixes.append(src.resolve().relative_to(top.resolve()).as_posix().rstrip('/') + '/')
        except ValueError:
            pass
    wanted = [n for n in names if n.endswith(SOURCES) and any(n.startswith(p) for p in prefixes)]
    cmake = [n for n in names if n.endswith('CMakeLists.txt') or n.endswith('.cmake')]
    texts = read_blobs(top, ref, wanted + cmake)
    undefined = undefined_macros([texts[n] for n in wanted], top, ref)
    src = []
    for n in wanted:
        prefix = next(p for p in prefixes if n.startswith(p))
        src.append((n[len(prefix):], compiled(texts[n], undefined)))
    return {'ref': ref, 'commit': commit, 'top': top, 'src': src, 'cmake': [(n, texts[n]) for n in cmake]}


def read_blobs(top, ref, names):
    """{name: text} of files at a commit (git cat-file --batch)."""
    out = git(top, 'cat-file', '--batch', data=''.join(f'{ref}:{n}\n' for n in names).encode('utf-8'))
    texts, at = {}, 0
    for n in names:
        header_end = out.index(b'\n', at)
        size = int(out[at:header_end].split()[2])
        texts[n] = out[header_end + 1:header_end + 1 + size].decode('utf-8', 'replace')
        at = header_end + 1 + size + 1
    return texts


# The CMake functions of layer/host/rexglue/CMakeLists.txt that write a title's bindings at build time from its
# generated code, and the tool each runs.
GENERATORS = {'any360_bind_xdk_crt': 'xdk_crt.py', 'any360_bind_d3d_textures': 'd3d_textures.py',
              'any360_bind_xapi_fibers': 'xapi_fibers.py', 'any360_bind_d3d_gpu_wait': 'xdk_d3d_wait.py'}
GENERATOR_CALL = re.compile(r'^[ \t]*(?P<function>' + '|'.join(GENERATORS) + r')\(\s*(?P<args>[^)]*)\)', re.M)


def generator_calls(cmake):
    """[(function, generated folder's name, module, extra arguments)] of the generator calls in a port's CMake files
    (the folder by its last component: generated/default, generated/<module>)."""
    calls = []
    for _, text in cmake:
        for m in GENERATOR_CALL.finditer(text):
            args = [a.strip('"') for a in re.findall(r'"[^"]*"|\S+', m.group('args'))]
            if len(args) < 2:
                continue
            rest = args[2:]
            calls.append((m.group('function'), args[1].rstrip('/').split('/')[-1], 'MODULE' in rest,
                          [a for a in rest if a != 'MODULE']))
    return calls


def generated_bindings(cfg, title, calls):
    """address -> {handler, file, name} of the bindings the port's generator calls write, run here on the title's
    generated folders (titles/<title>/progress.json "generated", matched by name) into out/library_progress/<title>/."""
    folders = cfg['generated'] if isinstance(cfg['generated'], list) else [cfg['generated']]
    by_name = {Path(g).name: g for g in folders}
    out_dir = ROOT / 'out' / 'library_progress' / title
    out_dir.mkdir(parents=True, exist_ok=True)
    bound = {}
    for function, folder, module, extra in calls:
        if folder not in by_name:
            continue
        out = out_dir / f"{folder}_{function[len('any360_bind_'):]}.cpp"
        cmd = [sys.executable, '-I', str(ROOT / 'tools' / GENERATORS[function]), '--generated', by_name[folder],
               '--out', str(out)]
        if module and function in ('any360_bind_xdk_crt', 'any360_bind_d3d_gpu_wait'):
            cmd.append('--module')
        if function == 'any360_bind_xdk_crt' and extra:
            cmd += ['--except', ','.join(extra)]
        subprocess.run(cmd, capture_output=True, check=True)
        for address, entry in generated_lines(out.read_text(encoding='utf-8', errors='replace'), out.name).items():
            bound.setdefault(address, entry)
    return bound


def generated_lines(text, file):
    """address -> {handler, file, name, build} of a generated binding file's bind lines (the comment after one names
    it; build: the fields of the constant a bind passes, `static const ... kName{...}`, as written)."""
    import inventory
    constants = dict(re.findall(r'static const [\w:]+ (k\w+)\s*\{([^}]*)\}', text))
    bound = {}
    for line in text.splitlines():
        m = inventory.BIND.search(line)
        if m and not line.lstrip().startswith('//'):
            handler = inventory.bind_handler(m)
            name = line.split('//', 1)[1].strip() if '//' in line else handler
            build = re.search(r'&(k\w+)', line)
            bound.setdefault(int(m.group('address'), 16), {'handler': handler, 'file': file, 'name': name,
                                                           'build': constants.get(build.group(1), '') if build else ''})
    return bound


NATIVES_H = ROOT / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' / 'host' / 'xdk_natives.h'
NATIVES_CPP = ROOT / 'layer' / 'host' / 'rexglue' / 'src' / 'xdk_natives.cpp'
HANDLER_BODY = re.compile(r'^(?:inline )?void (\w+)\(PPCContext& ctx[^)]*\)\s*\{(.*?)\n\}', re.M | re.S)


CRT_HANDLER = re.compile(r'^ANY360_XDK_CRT(?:_BUILD)?_HANDLER\((\w+),((?:[^\n]|\n(?!ANY360_))*?),\s*(true|false)\)[ \t]*\r?$',
                         re.M)


def crt_handler_flags(text):
    """{handler: checked} of the ANY360_XDK_CRT_HANDLER and ANY360_XDK_CRT_BUILD_HANDLER lines of a text."""
    return {name: flag == 'true' for name, _, flag in CRT_HANDLER.findall(text)}


def pending_handlers(texts=None):
    """{handler: 'unchecked' | 'wide64'} of Any360's handlers whose native, in the native mode, waits for
    any360_xdk_unchecked (off by default: the title's own code runs until the in-game check): an
    ANY360_XDK_CRT_HANDLER(..., false) or ANY360_XDK_CRT_BUILD_HANDLER(..., false), a handler whose native path is `g_unchecked && ...` or that runs the original
    when `!g_unchecked`; 'wide64': only for a parse build with wide64 set."""
    texts = texts if texts is not None else [p.read_text(encoding='utf-8') for p in (NATIVES_H, NATIVES_CPP)]
    out = {}
    for text in texts:
        for name, checked in crt_handler_flags(text).items():
            if not checked:
                out[name] = 'unchecked'
        for name, body in HANDLER_BODY.findall(text):
            if re.search(r'\(!build->wide64 \|\| g_unchecked\)', body):
                out[name] = 'wide64'
            elif re.search(r'if \(g_unchecked && |kNative && !g_unchecked\)', body):
                out[name] = 'unchecked'
    return out


def port_gates(files):
    """{macro: cvar} of the port's bind macros that run the title's own code unless a cvar that is false by default
    is on (`#define M(address, ...)` whose body returns to `__imp__` when a gate function is off, the gate reading
    REXCVAR_GET of a REXCVAR_DEFINE_BOOL(<cvar>, false, ...)); '?' for a gated macro whose gate cannot be read (a
    function or a cvar not found, a gate reading no cvar). A gate whose cvars are all on by default is left out."""
    text = '\n'.join(t for _, t in files)
    defaults = dict(re.findall(r'REXCVAR_DEFINE_BOOL\((\w+),\s*(true|false)', text))
    gates = {}
    for fn, body in re.findall(r'^bool (\w+)\(\)\s*\{(.*?)\n\}', text, re.M | re.S):
        gates[fn] = body
    out = {}
    for macro, body in re.findall(r'^#define (\w+)\(address\b[^)]*\)((?:[^\n]*\\\r?\n)*[^\n]*)', text, re.M):
        direct = re.search(r'if \(!REXCVAR_GET\((\w+)\)\) return __imp__', body)
        if direct:
            cvar = direct.group(1)
            if defaults.get(cvar) != 'true':
                out[macro] = cvar if defaults.get(cvar) == 'false' else '?'
            continue
        gate = re.search(r'if \(!(\w+)\(\)\) return __imp__', body)
        if not gate:
            if re.search(r'if \([^\n]*\)\s*return __imp__', body):
                out[macro] = '?'
            continue
        seen, todo, off, unread, cvars = set(), [gate.group(1)], '', False, 0
        while todo:
            fn = todo.pop()
            if fn in seen:
                continue
            if fn not in gates:
                unread = True
                continue
            seen.add(fn)
            for cvar in re.findall(r'REXCVAR_GET\((\w+)\)', gates[fn]):
                cvars += 1
                if defaults.get(cvar) == 'false':
                    off = off or cvar
                elif defaults.get(cvar) != 'true':
                    unread = True
            todo += re.findall(r'!(\w+)\(\)', gates[fn])
        if off or unread or not cvars:
            out[macro] = off or '?'
    return out


def pending_reason(entry, handlers, gates):
    """Why a bind waits for its in-game check (the switch, off by default), '?' when its gate cannot be read, or ''."""
    if entry.get('macro') in gates:
        return gates[entry['macro']]
    handler = re.split(r'::', entry.get('handler', ''))[-1]
    kind = handlers.get(handler)
    if kind == 'unchecked':
        return 'any360_xdk_unchecked'
    if kind == 'wide64':
        fields = [f.strip() for f in entry.get('build', '').split(',')]
        if len(fields) > 1 and fields[1] in ('true', 'false'):
            return 'any360_xdk_unchecked' if fields[1] == 'true' else ''
        return '?'
    return ''


# A binding whose kind runs the title's own code (any360/host/xdk_natives.h: kTitleCode, the D3D render and sampler
# state getters): the function is not bound to a native.
TITLE_CODE = re.compile(r'\(\s*(?:sub_|0x)?(?P<address>[0-9A-Fa-f]{8})\b[^\n]*?D3dState<[^\n]*?'
                        r'(?:d3d_fields::kGet\w+>>|GetRenderState<[\w:]*D3dRenderStateRead::k\w+>>)')


def title_code_bindings(files):
    """Addresses the port binds to a kind that runs the title's own code (TITLE_CODE)."""
    return {int(m.group('address'), 16) for _, text in files for m in TITLE_CODE.finditer(text)}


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
    import inventory
    tree = published(cfg)
    if tree is None:
        return None
    source_bound = inventory.bindings_in(tree['src'])
    rows = title_progress.functions(cfg, title, source_bound)
    generated_bound = generated_bindings(cfg, title, generator_calls(tree['cmake']))
    title_code = title_code_bindings(tree['src'])
    handlers, gates = pending_handlers(), port_gates(tree['src'])
    for rel, text in tree['src']:
        for a, g in generated_lines(text, rel).items():
            if a in source_bound and g['build'] and not source_bound[a].get('build'):
                source_bound[a]['build'] = g['build']
    pending = {}
    for a, e in list(generated_bound.items()) + list(source_bound.items()):
        reason = pending_reason(e, handlers, gates)
        if reason and a not in pending:
            pending[a] = reason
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
    bound, waiting = [], []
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
        elif r['state'] == 'native' and int(r['address'], 16) in pending:
            a = int(r['address'], 16)
            counts[cat]['pending'] += 1
            waiting.append({'address': f'0x{a:08X}', 'category': cat, 'name': names.get(a, ''),
                            'handler': r['handler'], 'switch': pending[a]})
        elif r['state'] == 'native':
            counts[cat]['bound'] += 1
            a = int(r['address'], 16)
            bound.append({'address': f'0x{a:08X}', 'category': cat, 'name': names.get(a, ''),
                          'handler': r['handler']})
        elif r['state'] == 'verified':
            counts[cat]['verified'] += 1
    return {'repo': f"{tree['commit']} ({tree['ref']})",
            'counts': {c: dict(counts[c]) for c in CATEGORIES if c in counts},
            'middleware': {c: middleware[c] for c in MIDDLEWARE if middleware[c]},
            **({'optional_build': cfg['any360_build_switch']} if cfg.get('any360_build_switch') else {}),
            **({'unproven': cfg['unproven']} if cfg.get('unproven') else {}),
            'bound': bound, 'pending': waiting}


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


def version_key(version):
    return tuple(int(x) for x in version.split('.')) if re.fullmatch(r'[\d.]+', version) else ()


def measured_slower(native, title):
    """An open finding says so, or the latest proof in the title that timed it found it under 1x the title's code."""
    if title in native['slower_in']:
        return True
    timed = [p for p in native['proofs'] if p['title'] == title and 'speed' in p]
    return bool(timed) and max(timed, key=lambda p: (version_key(p['version']), p['date']))['speed'] < 1


def apart_names(stored):
    """The names a title's covered, pacing and not_worth lists count apart."""
    return (set(stored.get('covered', [])) | set(stored.get('pacing', {}).get('functions', []))
            | {e['name'] for e in stored.get('not_worth', [])})


def ready_natives(title, natives, port, stored, recorded):
    """([{name, address, proven}], {reason: count}) of the natives (db/natives.json) a title can bind and does not.
    port: its snapshot entry; stored: its db/platform_functions.json entry; recorded(address): the snapshot holds a
    bind at that address when the port has one."""
    held = {int(b['address'], 16) for b in port['bound'] + port.get('pending', [])}
    apart = apart_names(stored)
    ready, left = [], Counter()
    for n in natives:
        if not n.get('bind') or n['state'] == 'title_code' or n['native'] in apart:
            continue
        if title not in n['known_in']:
            left['no_address'] += 1
            continue
        address = int(n['known_in'][title], 16)
        if address in held:
            continue
        if title in n['wrong_for']:
            left['wrong'] += 1
        elif measured_slower(n, title):
            left['slower'] += 1
        elif not recorded(address):
            left['not_recorded'] += 1
        else:
            ready.append({'name': n['native'], 'address': f'0x{address:08X}', 'proven': title in n['proven_in']})
    return sorted(ready, key=lambda e: e['name']), dict(sorted(left.items()))


def platform_range(title):
    """recorded(address) of ready_natives: refresh_title keeps the binds in the platform library ranges alone."""
    import inventory
    modules = inventory.load_modules(title)

    def recorded(address):
        module, kind = inventory.module_of(address, modules)
        return kind in ('library', 'middleware') and category_of(module, kind) in CATEGORIES
    return recorded


def write_platform(joined, snapshot):
    """db/platform_functions.json's counts for the titles in the snapshot: [total, bound] and the proofs."""
    data = load(PLATFORM)
    data['date'] = max(t['date'] for t in snapshot['titles'].values())
    data['about'] = ABOUT
    natives = load(DB / 'natives.json')['natives']
    for title, cats in joined.items():
        t = data['titles'].setdefault(title, {'estimated': False, 'counts': {}})
        counts = t['counts']
        for cat, c in cats.items():
            counts[cat] = [c['total'], c['bound']]
        t['proofs'] = {cat: {p: c[p] for p in PROOFS if c[p]} for cat, c in cats.items() if c['bound']}
        t['middleware'] = snapshot['titles'][title].get('middleware', {})
        s = snapshot['titles'][title]
        t['ready'], t['ready_left_out'] = ready_natives(title, natives, s, t, platform_range(title))
        t['waiting_for_check'] = {cat: c['pending'] for cat, c in s['counts'].items() if c.get('pending')}
        for key in ('optional_build', 'unproven'):
            t.pop(key, None)
            if s.get(key):
                t[key] = s[key]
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
        if t.get('optional_build'):
            lines.append(f'   "optional_build": {json.dumps(t["optional_build"])},')
        if t.get('unproven'):
            lines.append('   "unproven": [')
            lines.append(',\n'.join(f'    {json.dumps(u)}' for u in t['unproven']))
            lines.append('   ],')
        for key, fields in (('bound', ('address', 'category', 'name', 'handler')),
                            ('pending', ('address', 'category', 'name', 'handler', 'switch'))):
            entries = t.get(key, [])
            lines.append(f'   "{key}": [')
            for j, b in enumerate(entries):
                lines.append('    ' + json.dumps({k: b[k] for k in fields}) + (',' if j < len(entries) - 1 else ''))
            lines.append('   ]' + (',' if key == 'bound' else ''))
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
    md.append('| bound, waiting for the in-game check (not in use) | ' + ' | '.join(
        f'{sum(titles[n].get("waiting_for_check", {}).values()):,}' for n in names) + ' |')
    md.append('| Any360 build is optional (its switch) | ' + ' | '.join(
        titles[n].get('optional_build', '-') for n in names) + ' |')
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
