#!/usr/bin/env python3
"""The catalogue of Any360's natives, for the next ported games: what exists, its state, its proofs, its bind line.

Writes db/natives.json (one native a line) and docs/NATIVES.md, never edited by hand, from:
  db/xdk.json              the natives (any360 "native" and "title_code") and their address in each title
  db/native_bindings.json  their bind lines, settings and generators (hand-kept)
  db/native_proofs.json    their proofs and what is known against them, by title (hand-kept, tools/native_proofs.py)
  db/native_versions.json  the version each arrived in and its code last changed in (written here, from the git history)
  docs/perf/functions.json their speed and memory against the title's code

A native's state: title_code (a native written, the title's code kept on purpose); proven (a proof in a title at least, on
its code as it is); to_review (proven, but its file changed since, or a version is not known: read what changed);
proven_before_change (its own code changed after every proof); to_prove (no proof). A proof counts only in the title it
was made in. `wrong_for` and `slower_in` are the titles with an open finding, whatever the state. A value no source gives
is "unknown". `layout`: the D3dLayout fields its code names; a title whose layout lacks one may decline every call.

    python -I tools/native_catalogue.py            the three generated files
    python -I tools/native_catalogue.py --check    what the code, the database and the bind lines disagree on
"""
import argparse
import json
import re
import subprocess
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import any360_version
import d3d_layout_map
import library_progress
import native_proofs

ROOT = Path(__file__).resolve().parent.parent
DB = ROOT / 'db'
BINDINGS = DB / 'native_bindings.json'
VERSIONS = DB / 'native_versions.json'
NATIVES = DB / 'natives.json'
PAGE = ROOT / 'docs' / 'NATIVES.md'
HOST = ROOT / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' / 'host'
NATIVES_H = HOST / 'xdk_natives.h'
DRAW_H = HOST / 'd3d_draw.h'
FIBERS_H = HOST / 'guest_fibers.h'
XAPI_H = FIBERS_H.with_name('xapi_natives.h')
LUA_H = FIBERS_H.with_name('lua_natives.h')
ENGINES_H = HOST / 'engine_natives.h'
STATE_H = ROOT / 'layer' / 'xdk' / 'include' / 'any360' / 'xdk' / 'd3d_state.h'

FAMILIES = [('D3D', ('D3D',)), ('C runtime', ('CRT',)), ('XAPI and fibers', ('XAPI',)), ('XAudio', ('XAudio',)),
            ('Engines', ('Lionhead',)), ('Third-party libraries', ('Havok', 'Lua', 'libpng', 'zlib'))]
STATES = ('proven', 'to_review', 'proven_before_change', 'to_prove', 'title_code')
SHOWN = {'proven': 'proven', 'to_review': 'proven, to review', 'proven_before_change': 'proven before its last change',
         'to_prove': 'to prove', 'title_code': "title's code kept"}
HANDLER = re.compile(r'^(?:inline )?void (\w+)\(PPCContext& ctx, uint8_t\* base,\s*GuestFunction original', re.M)
HANDLER_LINE = re.compile(r'^ANY360_(?:XDK_(?:DOUBLE_TO_\w+|CRT_HANDLER|CRT_BUILD_HANDLER)\((\w+),|XAPI_HANDLER\((\w+)\))',
                          re.M)
MACRO = re.compile(r'^#define (ANY360_\w+)\(([^)]*)\)((?:[^\n]*\\\n)*[^\n]*)', re.M)


def family_of(library):
    for name, libraries in FAMILIES:
        if library in libraries:
            return name
    raise ValueError(f'library {library}: in no family of FAMILIES')


def load(path, default=None):
    return json.loads(path.read_text(encoding='utf-8')) if path.exists() else default


def split_args(text):
    parts, depth, cur = [], 0, ''
    for ch in text:
        depth += (ch in '(<{') - (ch in ')>}')
        if ch == ',' and depth == 0:
            parts.append(cur.strip())
            cur = ''
        else:
            cur += ch
    return parts + [cur.strip()]


def state_kinds(text):
    """The binding kinds of xdk_natives.h's d3d_state (D3dState<kind>), a boolean or bit template once a value; Field,
    GetRenderState and BlendField are given by their members instead (code_kinds)."""
    text = text[text.index('namespace d3d_state {'):]
    kinds, bases = set(), {'Field', 'GetRenderState', 'BlendField', 'RenderStateField'}
    for m in re.finditer(r'^(?:template <([^\n]*)>\n)?struct (\w+)(?: : (\w+)<[^\n]*>)? \{(.*?)\};', text, re.M | re.S):
        parameter, name, base, body = m.groups()
        if base:
            bases.add(base)
        elif 'kFunction =' not in body.split('\nstruct ')[0]:
            continue
        if parameter and parameter.startswith('bool '):
            kinds |= {f'{name}<false>', f'{name}<true>'}
        elif parameter and re.fullmatch(r'uint32_t kBit', parameter):
            kinds |= {f'{name}<0>', f'{name}<1>'}
        else:
            kinds.add(name)
    kinds |= set(re.findall(r'^using (\w+) =\s*RenderStateField<', text, re.M))
    return {k for k in kinds if k.split('<')[0] not in bases}


def members(text, enum):
    body = re.search(r'enum class ' + enum + r' : \w+ \{([^}]*)\}', text).group(1)
    return {x.strip() for x in re.sub(r'//[^\n]*', '', body).split(',') if x.strip()}


def code_kinds():
    """Everything a port can bind, as the headers have it: {'macros': {name: its number of arguments}, 'handlers': the
    handlers of xdk_natives.h, xapi_natives.h, lua_natives.h and guest_fibers.h, 'state': the D3dState kinds, 'draw': d3d_draw.h's, 'engine': the
    engines' bind macros}, and the handler each XAudio macro names."""
    natives, draw = NATIVES_H.read_text(encoding='utf-8'), DRAW_H.read_text(encoding='utf-8')
    xapi, lua = XAPI_H.read_text(encoding='utf-8'), LUA_H.read_text(encoding='utf-8')
    engines, state = ENGINES_H.read_text(encoding='utf-8'), STATE_H.read_text(encoding='utf-8')
    macros, named = {}, {}
    for m in MACRO.finditer(natives + '\n' + lua + '\n' + draw + '\n' + engines):
        if '_BIND' in m.group(1):
            macros[m.group(1)] = len(split_args(m.group(2)))
            h = re.search(r'rexglue::xdk::((?:XAudio|Zlib|Lua)\w+)\(', m.group(3))
            if h:
                named[m.group(1)] = h.group(1)
    handlers = {h for text in (natives, xapi, lua, FIBERS_H.read_text(encoding='utf-8')) for h in HANDLER.findall(text)
                if not h.startswith('Run') and not h.endswith('With')}
    kinds = state_kinds(natives)
    kinds |= {f'Field<{k}>' for k in re.findall(r'^inline constexpr D3dField (k\w+) =', state, re.M)}
    kinds |= {f'GetRenderState<{k}>' for k in members(state, 'D3dRenderStateRead')}
    kinds |= {f'BlendField<{k}>' for k in members(state, 'D3dBlendField')}
    return {'macros': macros, 'named': named, 'handlers': handlers | {a or b for a, b in HANDLER_LINE.findall(natives + '\n' + xapi)},
            'state': kinds,
            'draw': set(re.findall(r'^inline void (\w+(?:OrOriginal|With))\(PPCContext& ctx, uint8_t\* base, GuestFunction original\)', draw, re.M)),
            'engine': {m for m in macros if m.startswith('ANY360_ENGINE_BIND_')}}


def bound_kind(line, code):
    """(where, what) a bind line binds, of code_kinds()'s sets; raises ValueError on a line the code cannot take."""
    m = re.fullmatch(r'(ANY360_\w+)\((.*)\)', line)
    if not m:
        raise ValueError('not a bind line')
    macro, args = m.group(1), split_args(m.group(2))
    if macro not in code['macros']:
        raise ValueError(f'no macro {macro}')
    if len(args) != code['macros'][macro]:
        raise ValueError(f'{macro} takes {code["macros"][macro]} arguments, not {len(args)}')
    if args[0] != '<address>':
        raise ValueError('the first argument is not <address>')
    if macro in code['engine']:
        return 'engine', macro
    if macro in code['named']:
        return 'handlers', code['named'][macro]
    what = args[1]
    if macro == 'ANY360_D3D_BIND':
        where, what = 'draw', what.split('<')[0]
    elif what.startswith('D3dState<'):
        where, what = 'state', re.sub(r'(?:::)?(?:\w+::)+', '', what[len('D3dState<'):-1])
    else:
        where = 'handlers'
    if what not in code[where]:
        raise ValueError(f'no handler or kind {what} in the code')
    return where, what


def problems(rows, bindings, code):
    """What the database (db/xdk.json's rows), the bindings and the code disagree on."""
    out, bound = [], set()
    natives = {r['name'] for r in rows if r['any360'] in ('native', 'title_code')}
    entries = Counter(b['native'] for b in bindings['natives'])
    out += [f'{n}: {k} entries in db/native_bindings.json' for n, k in entries.items() if k > 1]
    out += [f'{n}: a native with no entry in db/native_bindings.json' for n in sorted(natives - set(entries))]
    out += [f'{n}: in db/native_bindings.json, not a native of db/xdk.json' for n in sorted(set(entries) - natives)]
    for b in bindings['natives']:
        if bool(b.get('bind')) == bool(b.get('in')):
            out.append(f"{b['native']}: `bind` or `in`, one of them")
        out += [f"{b['native']}: runs in {p}, which has no bind line" for p in b.get('in', [])
                if not any(x['native'] == p and x.get('bind') for x in bindings['natives'])]
        out += [f"{b['native']}: setting {s} not described" for s in b.get('settings', []) if s not in bindings['settings']]
        for line in b.get('bind', []):
            try:
                bound.add(bound_kind(line, code))
            except ValueError as e:
                out.append(f"{b['native']}: {line}: {e}")
    left = {h['handler']: h['why'] for h in bindings['handlers_without_entry']}
    every = {(w, k) for w in ('handlers', 'state', 'draw', 'engine') for k in code[w]}
    out += [f'{k}: a handler with no native in the database (db/xdk_seed.json, db/native_bindings.json)'
            for w, k in sorted(every - bound) if k not in left]
    names = {k for _, k in every}
    out += [f'{h}: in handlers_without_entry, not in the code' for h in left if h not in names]
    out += [f'{h}: in handlers_without_entry, and bound by a native' for h in left if h in {k for _, k in bound}]
    return out


# ---- the versions, from the git history

def git(*args):
    return subprocess.run(['git', '-C', str(ROOT), *args], capture_output=True, text=True, encoding='utf-8',
                          errors='replace', check=True).stdout


def commit_versions():
    """{commit: the first version with it}: the first v0.1.N tag at or after it on HEAD's history, else HEAD's own
    version (a commit not pushed yet)."""
    tags = {}
    for line in git('for-each-ref', '--format=%(refname:short) %(objectname) %(*objectname)', 'refs/tags/v*').splitlines():
        name, *objects = line.split()
        if native_proofs.version(name[1:]):
            tags[objects[-1]] = name[1:]
    out, version = {}, any360_version.version_of()
    for commit in git('rev-list', '--topo-order', 'HEAD').split():
        version = tags.get(commit, version)
        out[commit] = version
    return out


def arrivals(names, versions):
    out = {}
    for commit in git('log', '--reverse', '--format=%H', '--', 'layer/sys/native.json').split():
        try:
            listed = json.loads(git('show', f'{commit}:layer/sys/native.json')).get('xdk', [])
        except (json.JSONDecodeError, subprocess.CalledProcessError):
            continue
        for n in listed:
            if n in names:
                out.setdefault(n, versions.get(commit, 'unknown'))
    return out


def body_lines(text, start):
    """The lines (first, last) of the definition starting at `start`: to its closing brace, or its semicolon;
    a macro's call to its closing parenthesis."""
    opened, closed = '()' if text.startswith('ANY360_', start) else '{}'
    depth, i = 0, start
    while i < len(text):
        ch = text[i]
        if ch == opened:
            depth += 1
        elif ch == closed:
            depth -= 1
            if depth == 0:
                break
        elif ch == ';' and depth == 0:
            break
        i += 1
    return text.count('\n', 0, start), text.count('\n', 0, i)


# Not followed: the layout's fields are read one by one (Code.layout), and the verify's own code (which side runs, what is
# compared and counted, its reports) is not what a native computes.
LEFT_OUT = re.compile(r'(?:Crt)?SlowCall|Run\w*Slow|RunSides|RunDynamics|Resolve|ModeOf|'
                      r'SlowMode|Counters|Note(?:Shape|Verified)|Timed|Bound\w*|\w*RegisterDifference|CountD3dWait|D3dEndsWait|'
                      r'ReportTimes|kNames')

NATIVE_STEMS = {p.stem for p in (NATIVES_H, FIBERS_H, XAPI_H, LUA_H, DRAW_H, ENGINES_H)}
VERIFY_FILES = ('xdk_natives', 'engine_natives')


class Code:
    """The definitions of the natives' sources, and what a bind line reaches in them. A definition is (name, file): the
    handler and the function of layer/xdk it calls often share their name."""
    TYPE = re.compile(r'^(?:struct|class|union) (\w+)[^;{(]*\{', re.M)
    FUNCTION = re.compile(r'^(?!#|//|\s|ANY360_|return\b|namespace\b|using\b|template\b|struct \w+ |class |union |enum )'
                          r'[^\n;{}()=]*?\b(\w+)\s*\([^;{}]*\)[^;{}()]*\{', re.M)
    NAMED = re.compile(r'^(?:using (\w+) =|(?:(?:inline|static|extern|constexpr|const|constinit|alignas\(\w+\)|_+) )+'
                       r'[\w:<>, *]*?\b(k\w+)(?:\[[^\]\n]*\])*\s*[={]|#define (\w+)\(|'
                       r'ANY360_XDK_(?:DOUBLE_TO_\w+|CRT\w*)\((\w+),)', re.M)
    ATTRIBUTE = re.compile(r'__attribute__\(\([^\n]*?\)\)(?=\s)|\[\[[^\n]*?\]\]|\balignas\(\w+\)')
    USED = re.compile(r'(?<![.>\w])((?:[A-Z]|k[A-Z])\w+|[a-z_]\w+(?=\s*\())')

    def __init__(self):
        files = [NATIVES_H, FIBERS_H, XAPI_H, LUA_H, DRAW_H, ENGINES_H]
        for folder in ('layer/xdk/include', 'layer/xdk/src', 'layer/engines', 'layer/host/rexglue/src'):
            files += [p for p in sorted((ROOT / folder).rglob('*')) if p.suffix in ('.h', '.cpp')
                      and not re.search('test|bench|reference|harness', p.name)]
        self.lines, self.defined, self.uses, self.included = {}, {}, {}, {}
        for p in dict.fromkeys(files):
            text = p.read_text(encoding='utf-8', errors='replace')
            self.lines[p] = text.split('\n')
            text = self.ATTRIBUTE.sub(lambda m: '_' * len(m.group()), text)
            for m in [*self.TYPE.finditer(text), *self.FUNCTION.finditer(text), *self.NAMED.finditer(text)]:
                name = next(g for g in m.groups() if g)
                if name != 'D3dLayout' and not (p.stem in VERIFY_FILES and LEFT_OUT.fullmatch(name)):
                    self.defined.setdefault(name, {}).setdefault(p, []).append((p, *body_lines(text, m.start())))

    def body(self, place):
        p, a, b = place
        return '\n'.join(line.split('//')[0] for line in self.lines[p][a:b + 1])

    def seen(self, source):
        """The files a use in `source` can mean: itself, what it includes in turn, and the .cpp beside each of these."""
        if source not in self.included:
            by_name = {p.name: p for p in self.lines}
            out, todo = set(), [source]
            while todo:
                p = todo.pop()
                if p in out:
                    continue
                out.add(p)
                names = re.findall(r'^\s*#\s*include\s*["<]([^">]+)[">]', '\n'.join(self.lines[p]), re.M)
                todo += [by_name[n.split('/')[-1]] for n in names if n.split('/')[-1] in by_name]
                todo += [by_name[p.stem + '.cpp']] if p.suffix == '.h' and p.stem + '.cpp' in by_name else []
            self.included[source] = out
        return self.included[source]

    def meant(self, name, source, xdk):
        """The files whose definition of `name` a use in the file `source` means: layer/xdk's after `xdk::`, else the
        same file's, else those of the files it sees, else the only one of the natives' own files."""
        files = [p for p in self.defined.get(name, {}) if p in self.seen(source)]
        if not files and (source in (NATIVES_H, DRAW_H) or (ROOT / 'layer' / 'xdk') in source.parents):
            own = [p for p in self.defined.get(name, {}) if p.stem in NATIVE_STEMS or 'host' not in p.relative_to(ROOT).parts]
            files = own if len(own) == 1 else []
        inner = [p for p in files if (ROOT / 'layer' / 'xdk') in p.parents]
        if xdk and inner:
            return inner
        return [source] if source in files else files

    def named(self, key):
        """The definitions the code of the definition `key` names."""
        if key not in self.uses:
            name, source = key
            out = set()
            for place in self.defined[name][source]:
                text = self.body(place)
                members = set(re.findall(r'^\s+(?:\[\[[^\n]*?\]\] )?(?:static |constexpr |inline )+[^=;(\n]*\b(\w+)\(', text, re.M))
                for m in self.USED.finditer(text):
                    if m[1] in members or re.search(r'\b[A-Z]\w*(?:<[^<>;]*>)?::$', text[max(0, m.start() - 80):m.start()]):
                        continue  # a type's member: in the type's own body
                    out |= {(m[1], p) for p in self.meant(m[1], source, text.endswith('xdk::', 0, m.start()))}
            self.uses[key] = out - {key}
        return self.uses[key]

    def reached(self, line, code):
        """{(name, file): [(file, first line, last line)]}: the bind line's handler and every definition its code names,
        in turn."""
        where, what = bound_kind(line, code)
        homes = {'state': [NATIVES_H], 'handlers': [NATIVES_H, FIBERS_H, XAPI_H, LUA_H], 'draw': [DRAW_H], 'engine': [ENGINES_H]}[where]
        names = re.findall(r'\w+', what)
        if where == 'engine':
            what = 'Lionhead' + ''.join(w.capitalize() for w in what.split('LIONHEAD_')[1].split('_'))
            names = [n for n in self.defined if n.startswith(what)]
        out, todo = {}, [(n, p) for n in names for home in homes
                         for p in self.defined.get(n, {}) if p in self.seen(home)]
        while todo:
            key = todo.pop()
            if key not in out:
                out[key] = self.defined[key[0]][key[1]]
                todo += self.named(key)
        return out

    def of_native(self, native, bindings, code):
        by = {b['native']: b for b in bindings['natives']}
        b = by.get(native, {})
        lines = b.get('bind') or [line for p in b.get('in', []) for line in by[p]['bind']]
        out = {}
        for line in lines:
            out.update(self.reached(line, code))
        return out

    def layout(self, reached, fields):
        """The D3dLayout fields the reached code names, without the three dirty words of the reference layout: a title's own
        groups (dirty_word, dirty_top) replace them."""
        text = '\n'.join(self.body(place) for places in reached.values() for place in places)
        return sorted(set(re.findall(r'(?:\.|->|D3dLayout::)(\w+)\b', text)) & fields - {'state_dirty', 'fetch_dirty', 'constant_dirty'})


def no_effect_problems(entries, versions):
    """What is wrong in the list of the changes read as having no effect (`no_effect` of db/native_bindings.json): a commit
    that is not in HEAD's history or came in another version, or that does not touch the definition in the file."""
    out, seen = [], set()
    for e in entries:
        where = f"no_effect {e.get('native', '?')} / {e.get('definition', '?')}"
        missing = [f for f in ('native', 'definition', 'file', 'version', 'commit', 'reason') if not str(e.get(f, '')).strip()]
        if missing:
            out.append(f"{where}: no {', '.join(missing)}")
            continue
        key = e['native'], e['definition'], e['file'], e['commit']
        if key in seen:
            out.append(f'{where}: entered twice')
        seen.add(key)
        full = [c for c in versions if c.startswith(e['commit'])] if re.fullmatch('[0-9a-f]{8,40}', e['commit']) else []
        if len(full) != 1:
            out.append(f"{where}: no commit {e['commit']} in the history")
            continue
        if versions[full[0]] != e['version']:
            out.append(f"{where}: {e['commit']} came in {versions[full[0]]}, not {e['version']}")
        try:
            lines = git('blame', '-l', '-s', '-w', full[0], '--', e['file']).splitlines()
            text = git('show', f"{full[0]}:{e['file']}")
        except subprocess.CalledProcessError:
            out.append(f"{where}: no file {e['file']} at {e['commit']}")
            continue
        text = Code.ATTRIBUTE.sub(lambda m: '_' * len(m.group()), text)
        places = [body_lines(text, m.start()) for r in (Code.TYPE, Code.FUNCTION, Code.NAMED) for m in r.finditer(text)
                  if e['definition'] in m.groups()]
        if not any(line.lstrip('^').startswith(full[0][:39]) for a, b in places for line in lines[a:b + 1]):
            out.append(f"{where}: {e['commit']} does not touch it in {e['file']}")
    return out


def code_changes(bindings, code, versions):
    """{native: (version, what)}: the last change of the code its bind line reaches, and the function changed; when git
    gives none for a function, the last change of the files, what being "file <name>". A change listed in `no_effect` (this
    commit, in this definition, for this native) counts for nothing; a later one of the same lines does."""
    source, blames = Code(), {}
    short = {c[:39]: v for c, v in versions.items()}
    skipped = {}
    for e in bindings.get('no_effect', []):
        skipped.setdefault((e['native'], e['definition'], ROOT / e['file']), []).append(e['commit'][:39])

    def blamed(p):
        if p not in blames:
            lines = git('blame', '-l', '-s', '-w', 'HEAD', '--', p.relative_to(ROOT).as_posix()).splitlines()
            found = [line.split(' ', 1)[0].lstrip('^')[:39] for line in lines]
            blames[p] = [(native_proofs.version(short[c]) if short.get(c) else None, c) for c in found]
        return blames[p]
    out = {}
    for b in bindings['natives']:
        reached, functions = source.of_native(b['native'], bindings, code), []
        for (n, _), places in reached.items():
            for p, first, last in places:
                left = tuple(skipped.get((b['native'], n, p), ()))
                functions += [(v, n) for v, c in blamed(p)[first:last + 1] if v and not (left and c.startswith(left))]
        files = [] if functions else [(v, f'file {p.name}') for p in {place[0] for places in reached.values() for place in places}
                                      for v, _ in blamed(p) if v]
        if functions or files:
            v, what = max(functions or files)
            out[b['native']] = '.'.join(map(str, v)), what
    return out


def refresh_versions(rows, bindings, code):
    versions = commit_versions()
    names = {r['name'] for r in rows}
    came = arrivals(names, versions)
    changed = code_changes(bindings, code, versions)
    tagged = [native_proofs.version(v) for v in versions.values() if v != 'unknown']
    first = '.'.join(map(str, min(tagged)))
    out = {'_comment': 'The first version with each native (its name in layer/sys/native.json) and the one its code last '
                       'changed in, with what changed (git blame of its handler and of all the code the handler names; a '
                       'file alone when no function is known), by tools/native_catalogue.py. '
                       f'The versions are tagged from {first} on: {first} means then or before.',
           'first_tag': first, 'natives': {}}
    for b in bindings['natives']:
        n = b['native']
        out['natives'][n] = [b.get('arrived') or came.get(n, 'unknown'), *changed.get(n, ('unknown', 'unknown'))]
    lines = ['{', f' "_comment": {json.dumps(out["_comment"])},', f' "first_tag": "{first}",', ' "natives": {']
    lines.append(',\n'.join(f'  {json.dumps(n)}: {json.dumps(v)}' for n, v in out['natives'].items()))
    VERSIONS.write_bytes(('\n'.join(lines + [' }', '}', ''])).encode('utf-8'))


# ---- the catalogue

def speeds(name, aliases, index):
    """The native against the title's code (docs/perf/functions.json): the range of its rows, its worst memory a call,
    and its limit (library_progress's proof rule)."""
    every = library_progress.perf_rows(name, aliases, index)
    rows = [r for r in every if (r.get('versus') or '').startswith('title') and r.get('speed')]
    if not rows:
        return {'measured': bool(every), 'limit': library_progress.proof(every)} if every else {'measured': False, 'limit': 'unmeasured'}
    return {'measured': True, 'speed': [round(min(r['speed'] for r in rows), 2), round(max(r['speed'] for r in rows), 2)],
            'ns': [round(min(r['ns'] for r in rows), 2), round(max(r['ns'] for r in rows), 2)],
            'bytes': max((r.get('bytes') or 0) for r in rows), 'allocs': max((r.get('allocs') or 0) for r in rows),
            'limit': library_progress.proof(every), 'archives': sorted({r['archive'] for r in rows})}


def standing(proof, changed, what):
    """What the native's last change leaves of a proof: {} (it stands), {'before': ...} or {'review': why}."""
    v, c = native_proofs.version(proof['version']), native_proofs.version(changed)
    if v is None:
        return {'review': "the proof's version is not known"}
    if c is None:
        return {'review': "the version of the native's last change is not known"}
    if c <= v:
        return {}
    return {'review': f'its {what} changed in {changed}'} if what.startswith('file ') else {'before': changed}


def catalogue(xdk, seed, bindings, proofs, versions, index, layouts=None):
    binding = {b['native']: b for b in bindings['natives']}
    aliases = {f['name']: f.get('perf') for f in seed}
    out = []
    for r in xdk:
        if r['any360'] not in ('native', 'title_code'):
            continue
        name, b = r['name'], binding.get(r['name'], {})
        arrived, changed, what = versions.get(name, ['unknown'] * 3)
        kept = [{**{k: p[k] for k in ('title', 'address', 'kind', 'compared', 'version', 'date', 'speed') if k in p},
                 **standing(p, changed, what)} for p in proofs['proofs'] if p['native'] == name]
        now = {p['title'] for p in kept if 'before' not in p and 'review' not in p}
        review = {p['title'] for p in kept if 'review' in p} - now
        before = {p['title'] for p in kept} - now - review
        found = [f for f in proofs['findings'] if f['native'] == name]

        def titles(kind):
            return sorted({f['title'] for f in found if f['kind'] == kind and f['fixed'] == 'no'})
        e = {'native': name, 'family': family_of(r['library']), 'library': r['library']}
        if 'engine' in r:
            e['engine'] = r['engine']
        e['state'] = 'title_code' if r['any360'] == 'title_code' else (
            'proven' if now else 'to_review' if review else 'proven_before_change' if before else 'to_prove')
        e.update({'proven_in': sorted(now), 'to_review_in': sorted(review), 'proven_before_change_in': sorted(before),
                  'wrong_for': titles('wrong'), 'slower_in': titles('slower'),
                  'builds': b.get('variants', 'unknown'), 'known_in': r['titles'], 'arrived': arrived, 'changed': changed,
                  'changed_by': what,
                  **{k: b[k] for k in ('bind', 'in', 'generator', 'settings') if k in b},
                  'perf': speeds(name, aliases.get(name), index), 'proofs': kept})
        if (layouts or {}).get(name):
            e['layout'] = layouts[name]
        if found:
            e['findings'] = [{k: v for k, v in f.items() if k != 'native'} for f in found]
        out.append(e)
    order = [n for n, _ in FAMILIES]
    out.sort(key=lambda e: (order.index(e['family']), e['library'], e['native'].lower()))
    return out


def dump(entries):
    head = ('Every Any360 native a port can bind. Generated by tools/native_catalogue.py: never edited by hand '
            '(docs/NATIVES.md is the same, to read).')
    return ('{\n "_comment": ' + json.dumps(head) + ',\n "natives": [\n'
            + ',\n'.join('  ' + json.dumps(e, ensure_ascii=False) for e in entries) + '\n ]\n}\n')


def number(x):
    return f'{x:g}'


def speed_text(perf):
    if 'speed' not in perf:
        return 'unknown'
    a, b = perf['speed']
    memory = f"{number(perf['bytes'])} B, {number(perf['allocs'])} allocs" if perf['bytes'] or perf['allocs'] else '0 B'
    limit = {'limit': 'at its limit', '100x': '100x', 'open': 'limit open', 'unmeasured': 'limit unknown'}[perf['limit']]
    return (f'{number(a)}x' if a == b else f'{number(a)}-{number(b)}x') + f'; {memory}; {limit}'


def proven_text(e):
    parts = e['proven_in'] + [f'{t} (to review)' for t in e['to_review_in']]
    parts += [f"{t} (before its last change, {e['changed']})" for t in e['proven_before_change_in']]
    return ', '.join(parts) or '-'


def cell(text):
    return str(text).replace('|', '\\|').replace('\n', ' ')


def page(entries, settings):
    count = Counter(e['state'] for e in entries)
    lines = ['# Any360 natives: what a game can use', '',
             '<!-- Generated by tools/native_catalogue.py: do not edit. -->', '',
             '**A proof in one title proves nothing in another.** "Proven" always names its titles; in a new port nothing is '
             'proven yet, and each native it binds is still to prove on its own code.', '',
             f"{len(entries)} natives: {count['proven']} proven in at least one game, {count['to_review']} proven but to "
             f"review, {count['proven_before_change']} proven before their last change only, {count['to_prove']} still to "
             f"prove in any game, {count['title_code']} written but left to the title's own code, measured faster.", '',
             'A native is **proven** by a run on a title\'s own code with calls compared and 0 different results '
             '([db/native_proofs.json](../db/native_proofs.json)). **Proven before its last change** (with the version of the '
             'change): the native\'s code, or code it calls, changed after the proof, which is to make again. **To review**: '
             'only its file is known to have changed since, or a version is not known; it is not a sign that the native is '
             'wrong. The code of the verify is not followed: a native-mode call never runs it, so a change there leaves the '
             'proofs as they are. One exception: when a version corrects the verify because it compared too little, the proofs '
             'made by the old one are to review by hand, for what it did not compare. A change of a native read by hand as having '
             'no effect (code moved, the same body) leaves its proofs too: `no_effect` in '
             '[db/native_bindings.json](../db/native_bindings.json) lists each with its commit and the reason. **To prove**: no such run is recorded. *Not for* names the titles where it gives another result (wrong) or loses time (slower) '
             'today. "unknown" is a value no source gives; the versions are tagged from 0.1.568 on, which stands for "then or before".', '',
             'A native is counted here once, whatever the number of titles. The library inventory (`db/libs/`) counts addresses '
             'instead: one native is at several addresses, a title or more each (on 2026-12-25, in 0.1.1352, 14 titles gave '
             '1,866 addresses with a native). `known_in` in [db/natives.json](../db/natives.json) says where a function is in '
             'a title, not that its port runs the native there: the binds in service are those of each port, in '
             '`db/library_progress.json`. A proof stays listed when a port takes the bind out.', '',
             'For a new port: `python -I tools/native_port.py <title>` ([PIPELINE.md](PIPELINE.md)). '
             'The bind lines take the address without `0x`; the other `<...>` are the title\'s values, which the generator '
             'reads when there is one.', '', '| Family | Natives | Proven | To review | Proven before its last change | To prove | Title\'s code kept | Wrong or slower for a title |',
             '|---|---|---|---|---|---|---|---|']
    for family, _ in FAMILIES:
        es = [e for e in entries if e['family'] == family]
        c = Counter(e['state'] for e in es)
        lines.append(f"| {family} | {len(es)} | {' | '.join(str(c[s]) for s in STATES)} | "
                     f"{sum(1 for e in es if e['wrong_for'] or e['slower_in'])} |")
    lines += ['', '## Settings', '']
    lines += [f'- `{k}`: {v}' for k, v in settings.items()]
    for family, _ in FAMILIES:
        es = [e for e in entries if e['family'] == family]
        lines += ['', f'## {family}', '',
                  '| Native | State | Proven in | Not for | Since, changed | Against the title\'s code | Bind |', '|---|---|---|---|---|---|---|']
        for e in es:
            against = [f'{t} (wrong)' for t in e['wrong_for']] + [f'{t} (slower)' for t in e['slower_in']]
            if 'bind' in e:
                bind = '<br>'.join(f'`{l}`' for l in e['bind'])
                if 'generator' in e:
                    bind += f"<br>written by `{e['generator']}`"
            else:
                bind = 'inside ' + ', '.join(e.get('in', ['unknown']))
            if e.get('settings'):
                bind += '<br>needs ' + ', '.join(f'`{s}`' for s in e['settings'])
            name = f"`{e['native']}`" + (f" ({e['library']})" if family == 'Third-party libraries' else '')
            if 'engine' in e:
                name += f" ({e['engine']['name']} {e['engine']['version']})"
            lines.append('| ' + ' | '.join(cell(x) for x in (
                name, SHOWN[e['state']], proven_text(e), ', '.join(against) or '-',
                f"{e['arrived']}, {e['changed']}", speed_text(e['perf']), bind)) + ' |')
        notes = [(e, f) for e in es for f in e.get('findings', [])]
        variants = [e for e in es if e['builds'] != 'unknown']
        if notes or variants:
            lines += ['', f'### {family}: builds and traps', '']
            lines += [f"- `{e['native']}`: {e['builds']}." for e in variants]
            for e, f in notes:
                where = f['title'] + (f" {f['address']}" if 'address' in f else '')
                fixed = '' if f['kind'] == 'trap' and f['fixed'] == 'no' else f", {'open' if f['fixed'] == 'no' else 'fixed in ' + f['fixed']}"
                lines.append(f"- `{e['native']}`, {f['kind']} ({where}{fixed}): {f['note']}")
    return '\n'.join(lines) + '\n'


def generate():
    """(db/natives.json, docs/NATIVES.md) as the repository's files give them today."""
    xdk, bindings = load(DB / 'xdk.json'), load(BINDINGS)
    source, code = Code(), code_kinds()
    fields = {f.split('[')[0] for f in d3d_layout_map.layout_defaults()} - d3d_layout_map.HEADER
    library = {r['name']: r['library'] for r in load(DB / 'xdk.json')}
    layouts = {b['native']: source.layout(source.of_native(b['native'], bindings, code), fields) for b in bindings['natives']
               if library.get(b['native']) == 'D3D'}
    entries = catalogue(xdk, load(DB / 'xdk_seed.json')['functions'], bindings, load(native_proofs.PROOFS),
                        load(VERSIONS, {'natives': {}})['natives'], library_progress.perf_index(), layouts)
    return dump(entries), page(entries, bindings['settings'])


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    found = problems(load(DB / 'xdk.json'), load(BINDINGS), code_kinds()) + native_proofs.repository_problems()
    if load(BINDINGS).get('no_effect'):
        found += no_effect_problems(load(BINDINGS)['no_effect'], commit_versions())
    if found:
        print('\n'.join(found))
        return 1
    if not args.check:
        refresh_versions(load(DB / 'xdk.json'), load(BINDINGS), code_kinds())
    data, text = generate()
    if args.check:
        stale = [p.name for p, t in ((NATIVES, data), (PAGE, text)) if not p.exists() or p.read_text(encoding='utf-8') != t]
        print('out of date: ' + ', '.join(stale) if stale else 'up to date')
        return bool(stale)
    NATIVES.write_bytes((data).encode('utf-8'))
    PAGE.write_bytes((text).encode('utf-8'))
    c = Counter(e['state'] for e in json.loads(data)['natives'])
    print(f"{sum(c.values())} natives: " + ', '.join(f'{c[s]} {s}' for s in STATES))
    return 0


if __name__ == '__main__':
    sys.exit(main())
