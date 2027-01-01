#!/usr/bin/env python3
"""Progress report of one title's rewrite, written into the title's own repository (docs/progress/).

A title is done when nothing of the Xbox 360 or of ReXGlue's runtime is left under it: its system calls on
any360::sys, its graphics on any360::gfx, Any360 as the host, and its game code as portable C++. This tool measures
each of those from what is on disk and writes, for humans first:

  progress.svg    bars for the four axes, then two maps: every function by module, every system call by group
  PROGRESS.md     the same as tables: every system call with its state, every module, every rewritten function
  ROADMAP.md      what is missing, in the order it is worked on, with the functions and calls each step still needs
  functions.csv   one row per function of the title: address, module, kind, instructions, state, handler, file
  progress.json   the counts (history.json keeps one entry a day)
and refreshes the block between <!-- progress:begin --> and <!-- progress:end --> in the title's README.

Sources: the title's generated code (the function list and the import table), its port sources (the functions bound
to C++), its golden tests (the functions verified against the recompiled original), titles/<title>/modules.json
(named address ranges), the names Any360 has for the title's library functions (db/xdk_seed.json, its d3d_names.json and
crt_names.json: one that sits outside the library ranges is still a library function), db/system_calls.json and db/gpu.json (what Any360 provides), the binder's
system_exports.inc (the group each call switches with) and rexglue.h (the graphics calls), docs/SYS_BINDING.md's State of each step table (the
host's steps), and
titles/<title>/progress.json:

  {"name": "Crackdown", "github": "GaetanVigner/CrackdownRewrite", "out": "<title repo>/docs/progress",
   "generated": "<recomp>/generated/default" (or a list: one folder per code module, an executable and its XEX DLLs),
   "port_src": ["<recomp>/src"], "golden": "<recomp>/tests/golden",
   "sys": {"where": "all eight groups, by default (`--any360_sys_groups=none` for ReXGlue's kernel)"},
   "gfx": {"where": "by default (`--any360_gpu=false` for ReXGlue's GPU)", "todo": ["what is left"]},
   "open": ["known problems"], "next": ["title-specific work that is not a missing function"]}

A system call counts as on any360::sys when the port binds it (through system_exports.inc, the graphics binding, or an
override of its own that calls Any360's) and a plain launch uses it: its group is in the port's SetDefaultSystemGroups, or
for a graphics call any360_gpu is on by default. Bound behind a flag that is off by default, it is `opt-in`. One Any360 has
and no binding reaches is `unbound`. ReXGlue's runtime answers both.

Addresses, counts and public API names only: no game code or data.

  python tools/title_progress.py crackdown [--out <dir>]      (after tools/build_db.py)
"""
import argparse
import csv
import json
import re
import sys
from collections import Counter, defaultdict
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import any360_version  # noqa: E402
import inventory  # noqa: E402
import library_progress  # noqa: E402
from gen_host_binding import GROUPS  # noqa: E402

EXPORTS_INC = ROOT / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' / 'host' / 'system_exports.inc'
GRAPHICS_H = EXPORTS_INC.parent / 'rexglue.h'
COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/', re.S)
SYSTEM_GROUPS = ['stateless', 'files', 'objects', 'threads', 'memory', 'xam', 'input', 'audio']
GROUP_ORDER = SYSTEM_GROUPS + ['video', 'other']
CALL_STATES = [
    ('any360', '#2da44e', 'on any360::sys in this title'),
    ('opt-in', '#1f6feb', "bound to any360::sys behind a flag that is off by default: ReXGlue's runtime answers it"),
    ('ready', '#79c0ff', 'native in Any360, its binding not in this title yet'),
    ('unbound', '#8957e5', "native in Any360, bound by nothing yet: ReXGlue's runtime answers it"),
    ('runtime', '#6e7681', "ReXGlue's runtime, not in Any360"),
    ('stub', '#bf8700', 'a stub in every runtime'),
    ('missing', '#cf222e', 'provided by nothing'),
]
FUNCTION_STATES = [
    ('native', '#2da44e', 'rewritten: bound to C++'),
    ('verified', '#1f6feb', 'checked against the original in the sandbox'),
    ('library', '#8957e5', 'SDK code, replaced as a unit by Any360'),
    ('middleware', '#1b7c83', 'third-party engine code (physics, AI, video ...): kept or relinked, not rewritten'),
    ('recompiled', '#30363d', 'recompiled PowerPC, still to rewrite'),
]
OUTSIDE = 'library functions among the game code'
STATUS_NAME = {'N': 'native', 'V': 'verified', 'L': 'library', 'M': 'middleware', 'R': 'recompiled'}


def read(path):  # newlines as they are on disk
    return Path(path).read_bytes().decode('utf-8', errors='replace').replace('\r\n', '\n')


def binder_groups():
    """call name -> the binder group it switches with (stateless, files, ...)."""
    return {name: group[1:].lower()
            for name, group in re.findall(r'ANY360_REXGLUE_BIND_[A-Z_]+\(([A-Za-z0-9_]+), (k[A-Za-z]+)', read(EXPORTS_INC))}


def graphics_names():
    """The calls rexglue.h's ANY360_REXGLUE_GRAPHICS_EXPORTS binds."""
    text = COMMENT.sub('', read(GRAPHICS_H))
    macro = re.search(r'#define ANY360_REXGLUE_GRAPHICS_EXPORTS\(\)((?:[^\n]*\\\n)*[^\n]*)', text)[1]
    return set(re.findall(r'ANY360_REXGLUE_BIND_GRAPHICS\((\w+)\)', macro))


def port_texts(cfg):
    return [read(p) for src in cfg.get('port_src', []) for p in sorted(Path(src).rglob('*'))
            if p.suffix in ('.cpp', '.h', '.hpp', '.inc')]


def bound_calls(texts, exports, graphics):
    """The system calls a port's sources bind to Any360: those of system_exports.inc (`exports`) it does not skip, those of
    the graphics binding (`graphics`), and those an override of its own hands to any360_<name>."""
    out = set()
    for text in (COMMENT.sub('', t) for t in texts):
        if re.search(r'#\s*include\s*"any360/host/system_exports\.inc"', text):
            out |= set(exports) - set(re.findall(r'#\s*define\s+ANY360_REXGLUE_SKIP_(\w+)', text))
        if re.search(r'^\s*ANY360_REXGLUE_GRAPHICS_EXPORTS\(\)', text, re.M):
            out |= graphics
        out |= set(re.findall(r'^\s*ANY360_REXGLUE_BIND_GRAPHICS\((\w+)\)', text, re.M))
        out |= set(re.findall(r'\bany360_(\w+)\s*\(', text))
        if 'any360_##' in text:
            out |= set(re.findall(r'^\s*[A-Z]\w*\((\w+)\)', text, re.M))
    return out


def defaults(texts):
    """(the system groups, whether the graphics) a plain launch of a port runs on Any360: SetDefaultSystemGroups' value and
    the default of its any360_gpu setting."""
    code = '\n'.join(COMMENT.sub('', t) for t in texts)
    named = {g.strip() for value in re.findall(r'\bSetDefaultSystemGroups\(\s*"([^"]*)"', code) for g in value.split(',')}
    groups = set(SYSTEM_GROUPS) if 'all' in named else named & set(SYSTEM_GROUPS)
    return groups, re.search(r'\bREXCVAR_DEFINE_BOOL\(\s*any360_gpu\s*,\s*true\b', code) is not None


def call_state(call, group, bound, bindable, on, gfx):
    """The state of one import (CALL_STATES). call: its row of db/system_calls.json; bound: the port binds it; bindable:
    one of Any360's bindings has it; on, gfx: defaults()."""
    if call.get('any360') in ('native', 'uncertain'):
        if not bound:
            return 'ready' if bindable else 'unbound'
        return 'any360' if group in on or (group == 'video' and gfx) else 'opt-in'
    return {'implemented': 'runtime', 'stub': 'stub'}.get(call.get('reference'), 'missing')


def system_calls(cfg, texts):
    db = {c['name']: c for c in json.loads(read(ROOT / 'db' / 'system_calls.json'))}
    groups, graphics = binder_groups(), graphics_names() | {'VdSwap'}
    bound = bound_calls(texts, groups, graphics - {'VdSwap'})
    names = set()
    for path in inventory.generated_files(cfg['generated'], '*_init.cpp'):
        names |= set(re.findall(r'__imp__([A-Za-z0-9_]+) \}', read(path)))
    on, gfx = defaults(texts)
    calls = []
    for name in sorted(names):
        c = db.get(name, {})
        # A call the binder does not override yet goes with the group its reference group maps to.
        group = groups.get(name) or ('video' if c.get('group') == 'video'
                                     else (GROUPS.get(c.get('group')) or 'kOther')[1:].lower())
        state = call_state(c, group, name in bound, name in groups or name in graphics, on, gfx)
        calls.append({'name': name, 'library': c.get('library', '?'), 'group': group, 'state': state})
    return calls


def functions(cfg, title, bound=None):
    """The title's functions and their states; bound: the port's bindings (inventory.bindings_in) when read
    elsewhere than its sources on disk."""
    sizes = inventory.functions(cfg['generated'])
    if bound is None:
        bound = {}
        for src in cfg.get('port_src', []):
            for address, entry in inventory.bindings(Path(src)).items():
                bound.setdefault(address, entry)
    verified = inventory.goldens(Path(cfg['golden'])) if cfg.get('golden') else set()
    modules = inventory.load_modules(title)
    rows = []
    for address in sorted(sizes):
        module, kind = inventory.module_of(address, modules)
        status = ('N' if address in bound else 'V' if address in verified else 'L' if kind == 'library'
                  else 'M' if kind == 'middleware' else 'R')
        b = bound.get(address, {})
        rows.append({'address': f'{address:08X}', 'module': module, 'kind': kind, 'instructions': sizes[address],
                     'state': STATUS_NAME[status], 'handler': b.get('handler', ''),
                     'file': b.get('impl') or b.get('file', ''), 'macro': b.get('macro', '')})
    return rows


def engine_names(title, seed):
    """{address: engine} of the title's functions db/xdk_seed.json gives to a studio's engine (layer/engines/)."""
    return {int(f['titles'][title], 16): f['engine']['name'] for f in seed if 'engine' in f and f['titles'].get(title)}


def outside_ranges(rows, names, engines):
    """Gives the functions of game ranges that are not the game's own their kind: `engine` for those of `engines` (by
    address) or bound by an ANY360_ENGINE_BIND line; `library` for those Any360 has a library name for (`names`, by
    address) or that the port binds to another Any360 native."""
    for r in rows:
        engine = engines.get(int(r['address'], 16)) or (
            r['macro'].startswith('ANY360_ENGINE_BIND_') and r['macro'].split('_')[3].lower())
        if r['kind'] == 'game' and engine:
            r['module'], r['kind'] = f'{engine} engine', 'engine'
        elif r['kind'] == 'game' and (int(r['address'], 16) in names or r['macro'].startswith('ANY360_')):
            r['module'], r['kind'] = OUTSIDE, 'library'
            if r['state'] == 'recompiled':
                r['state'] = 'library'
    return rows


def any360_steps():
    """The State of each step table of docs/SYS_BINDING.md: [(step, what, state)]."""
    text = read(ROOT / 'docs/SYS_BINDING.md')
    start = text.index('## State of each step')
    section = text[start:text.index('\n## ', start)]
    # Links relative to Any360's docs point into Any360 from a title's repository.
    section = re.sub(r'\]\((?!https?:)', '](https://github.com/GaetanVigner/Any360/blob/main/docs/', section)
    return [(int(n), what.strip(), state.strip())
            for n, what, state in re.findall(r'^\| (\d+) \| (.*?) \| (.*?) \|$', section, re.M)]


# --- drawing -----------------------------------------------------------------------------------------------------

def squarify(items, x, y, w, h):
    """items: [(key, weight)] sorted by weight descending -> [(key, x, y, w, h)]."""
    total = sum(weight for _, weight in items)
    if not items or total <= 0 or w <= 0 or h <= 0:
        return []
    scale = w * h / total
    areas = [(key, weight * scale) for key, weight in items]
    out = []

    def worst(row, side):
        s = sum(a for _, a in row)
        return max(max(side * side * a / (s * s), (s * s) / (side * side * a)) for _, a in row)

    while areas:
        side = min(w, h)
        row = [areas.pop(0)]
        while areas and worst(row + [areas[0]], side) <= worst(row, side):
            row.append(areas.pop(0))
        s = sum(a for _, a in row)
        if w >= h:
            cw = s / h
            cy = y
            for key, a in row:
                out.append((key, x, cy, cw, a / cw))
                cy += a / cw
            x += cw
            w -= cw
        else:
            ch = s / w
            cx = x
            for key, a in row:
                out.append((key, cx, y, a / ch, ch))
                cx += a / ch
            y += ch
            h -= ch
    return out


def esc(text):
    return str(text).replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


def treemap(out, x0, y0, w, h, title, groups, states):
    """groups: [(name, {state: count})]: a block per group, sized by its count, its cells coloured by state."""
    out.append(f'<text class="h" x="{x0}" y="{y0 - 10}">{esc(title)}</text>')
    out.append(f'<rect x="{x0}" y="{y0}" width="{w}" height="{h}" fill="#0d1117"/>')
    weights = sorted(((name, sum(cells.values())) for name, cells in groups), key=lambda i: -i[1])
    cells_by = dict(groups)
    color = {s: c for s, c, _ in states}
    # One cell stands for the same number of items everywhere in the map (about 1,200 cells in all).
    per = max(1, sum(weight for _, weight in weights) // 1200)
    for name, bx, by, bw, bh in squarify(weights, x0, y0, w, h):
        cells = [(s, cells_by[name].get(s, 0)) for s, _, _ in states if cells_by[name].get(s, 0)]
        units = []
        for state, c in cells:
            units += [state] * max(1, round(c / per))
        cols = max(1, round((len(units) * bw / max(bh, 1)) ** 0.5))
        rows = max(1, -(-len(units) // cols))
        cw, ch = bw / cols, bh / rows
        for i, state in enumerate(units):
            out.append(f'<rect x="{bx + (i % cols) * cw:.1f}" y="{by + (i // cols) * ch:.1f}" '
                       f'width="{max(cw - .6, .3):.1f}" height="{max(ch - .6, .3):.1f}" fill="{color[state]}"/>')
        detail = ', '.join(f'{c:,} {s}' for s, c in cells)
        out.append(f'<rect x="{bx:.1f}" y="{by:.1f}" width="{bw:.1f}" height="{bh:.1f}" fill="none" stroke="#0d1117" '
                   f'stroke-width="2"><title>{esc(name)}: {detail}</title></rect>')
        if bw > 6.2 * len(name) + 8 and bh > 14:
            out.append(f'<text x="{bx + 4:.1f}" y="{by + 12:.1f}" fill="#ffffff" font-size="10" '
                       f'paint-order="stroke" stroke="#0d1117" stroke-width="3">{esc(name)}</text>')


def legend(out, x, y, entries, per_row=2, spacing=320):
    for i, (label, color) in enumerate(entries):
        lx, ly = x + (i % per_row) * spacing, y + (i // per_row) * 17
        out.append(f'<rect x="{lx}" y="{ly}" width="11" height="11" rx="2" fill="{color}"/>')
        out.append(f'<text class="t" x="{lx + 16}" y="{ly + 10}">{esc(label)}</text>')


def bar(out, y, label, segments, total, text):
    """One axis: segments [(count, color)] over total, the label left and the numbers right."""
    x0, w = 300, 480
    out.append(f'<text class="b" x="20" y="{y + 15}">{esc(label)}</text>')
    out.append(f'<rect x="{x0}" y="{y}" width="{w}" height="20" rx="4" fill="#30363d"/>')
    x = x0
    for count, color in segments:
        sw = w * count / max(total, 1)
        if count and sw < 2:
            sw = 2  # a sliver that stays visible
        out.append(f'<rect x="{x:.1f}" y="{y}" width="{sw:.1f}" height="20" rx="4" fill="{color}"/>')
        x += sw
    out.append(f'<text class="v" x="{x0 + w + 12}" y="{y + 15}">{esc(text)}</text>')


def percent(part, total):
    share = part / max(total, 1) * 100
    if 0 < share < 0.01:
        return '<0.01%'
    return f'{share:.0f}%' if share >= 10 or share == 0 else f'{share:.1f}%' if share >= 0.1 else f'{share:.2f}%'


# --- report ------------------------------------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('title')
    parser.add_argument('--out', type=Path, help='where to write (default: the "out" of titles/<title>/progress.json)')
    parser.add_argument('--readme', type=Path, help='a README whose <!-- progress:begin/end --> block to refresh')
    parser.add_argument('--any360', default='HEAD', help='the Any360 revision the title was built and tested with')
    args = parser.parse_args()
    any360 = any360_version.long_version(args.any360)
    cfg = json.loads(read(ROOT / 'titles' / args.title / 'progress.json'))
    out_dir = args.out or Path(cfg['out'])
    out_dir.mkdir(parents=True, exist_ok=True)
    today = date.today().isoformat()
    name = cfg['name']

    texts = port_texts(cfg)
    calls = system_calls(cfg, texts)
    seed = json.loads(read(ROOT / 'db' / 'xdk_seed.json'))['functions']
    rows = outside_ranges(functions(cfg, args.title), library_progress.names_by_address(args.title, seed),
                          engine_names(args.title, seed))
    gpu = [u for u in json.loads(read(ROOT / 'db' / 'gpu.json')) if u['state'] != 'nosource']
    steps = any360_steps()
    gfx_bound = bool(bound_calls(texts, (), graphics_names()) & graphics_names())
    sys_cfg = cfg.get('sys', {})
    gfx_cfg = {'where': 'its graphics calls bound', **cfg.get('gfx', {}), 'bound': gfx_bound, 'default': defaults(texts)[1]}

    call_count = Counter(c['state'] for c in calls)
    state_count = Counter(r['state'] for r in rows)
    instructions = Counter()
    for r in rows:
        instructions[r['state']] += r['instructions']
    total_instructions = sum(instructions.values())
    gpu_native = sum(1 for u in gpu if u['state'] == 'native')
    game_rows = [r for r in rows if r['kind'] == 'game']
    middleware_rows = [r for r in rows if r['kind'] == 'middleware']
    game_total = len(game_rows)
    game_native = sum(1 for r in game_rows if r['state'] == 'native')
    game_verified = sum(1 for r in game_rows if r['state'] == 'verified')
    engine_rows = [r for r in rows if r['kind'] == 'engine']
    engine_native = sum(1 for r in engine_rows if r['state'] == 'native')
    library_rows = [r for r in rows if r['kind'] == 'library']
    library_native = sum(1 for r in library_rows if r['state'] == 'native')

    modules = defaultdict(lambda: {'kind': 'game', 'functions': 0, 'instructions': 0, 'native': 0, 'verified': 0,
                                   'library': 0, 'middleware': 0, 'recompiled': 0})
    for r in rows:
        m = modules[r['module']]
        m['kind'] = r['kind']
        m['functions'] += 1
        m['instructions'] += r['instructions']
        m[r['state']] += 1
    by_group = defaultdict(Counter)
    for c in calls:
        by_group[c['group']][c['state']] += 1
    groups = [g for g in GROUP_ORDER if g in by_group]

    summary = {
        'title': name, 'date': today, 'any360': any360,
        'system_calls': {'total': len(calls), **{s: call_count.get(s, 0) for s, _, _ in CALL_STATES}},
        'gpu_units': {'total': len(gpu), 'native': gpu_native, 'bound': bool(gfx_cfg.get('bound'))},
        'functions': {'total': len(rows), **{s: state_count.get(s, 0) for s, _, _ in FUNCTION_STATES}},
        'game_functions': {'total': game_total, 'native': game_native, 'verified': game_verified},
        'engine_functions': {'recognised': len(engine_rows), 'native': engine_native},
        'instructions': {'total': total_instructions, **{s: instructions.get(s, 0) for s, _, _ in FUNCTION_STATES}},
    }
    (out_dir / 'progress.json').write_text(json.dumps(summary, indent=1) + '\n', encoding='utf-8')
    history_path = out_dir / 'history.json'
    history = json.loads(read(history_path)) if history_path.exists() else []
    history = [h for h in history if isinstance(h, dict) and h.get('date') != today and 'system_calls' in h]
    history.append({k: summary[k] for k in ('date', 'any360', 'system_calls', 'gpu_units', 'functions', 'game_functions')})
    history_path.write_text(json.dumps(history, indent=1) + '\n', encoding='utf-8')

    with open(out_dir / 'functions.csv', 'w', newline='', encoding='utf-8') as f:
        writer = csv.writer(f, lineterminator='\n')
        writer.writerow(['address', 'module', 'kind', 'instructions', 'state', 'handler', 'file'])
        for r in rows:
            writer.writerow([r['address'], r['module'], r['kind'], r['instructions'], r['state'], r['handler'], r['file']])

    # --- the picture
    width = 1100
    svg = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="760" viewBox="0 0 {width} 760" '
           'font-family="Segoe UI, Helvetica, Arial, sans-serif" font-size="12">',
           '<style>.t{fill:#8b949e}.h{fill:#c9d1d9;font-size:14px;font-weight:600}'
           '.b{fill:#c9d1d9;font-size:14px}.v{fill:#c9d1d9;font-size:13px}</style>',
           '<rect width="100%" height="100%" fill="#161b22"/>',
           f'<text class="h" x="20" y="30" style="font-size:19px">{esc(name)}: how much of the game runs on its own '
           'code</text>',
           f'<text class="t" x="20" y="50">{today}. Green is done. Generated by Any360\'s tools/title_progress.py; '
           'tables in PROGRESS.md, what is missing in ROADMAP.md.</text>']
    sys_note = f'{call_count["any360"]} of {len(calls)}'
    if call_count['opt-in']:
        sys_note += f' (+{call_count["opt-in"]} opt-in)'
    if call_count['ready']:
        sys_note += f' (+{call_count["ready"]} ready in Any360)'
    if call_count['unbound']:
        sys_note += f' (+{call_count["unbound"]} not bound)'
    bar(svg, 70, 'System calls on any360::sys', [(call_count['any360'], '#2da44e'), (call_count['opt-in'], '#1f6feb'),
                                                  (call_count['ready'], '#79c0ff'),
                                                  (call_count['unbound'], '#8957e5')], len(calls), sys_note)
    gfx_note = f'{gpu_native} of {len(gpu)} GPU features'
    gfx_note += (', opt-in' if gfx_cfg.get('default') is False else '') if gfx_cfg.get('bound') else ', not bound here'
    bar(svg, 100, 'Graphics on any360::gfx', [(gpu_native, '#2da44e' if gfx_bound and gfx_cfg['default'] else '#1f6feb')], len(gpu),
        gfx_note)
    host_done = sum(1 for n, _, s in steps if n in (13, 14) and s.startswith('done'))
    host_partial = sum(1 for n, _, s in steps if n in (13, 14) and s.startswith('partial'))
    bar(svg, 130, 'Host: loader, threads, window', [(host_done, '#2da44e'), (host_partial * 0.25, '#bf8700')], 2,
        "ReXGlue's host still" if not host_done else f'{host_done} of 2 parts on Any360')
    bar(svg, 160, 'Game code rewritten in C++', [(game_native, '#2da44e'), (game_verified, '#1f6feb')], game_total,
        f'{game_native:,} of {game_total:,} functions ({percent(game_native, game_total)})'
        + (f', {game_verified:,} verified' if game_verified else ''))

    if engine_rows:
        bar(svg, 190, "Studio's shared engine", [(engine_native, '#2da44e')], len(engine_rows),
            f'{engine_native:,} of {len(engine_rows):,} recognised so far')
    function_groups = [(m, {s: v[s] for s, _, _ in FUNCTION_STATES}) for m, v in modules.items()]
    treemap(svg, 20, 232, 640, 400, f'The game\'s {len(rows):,} functions, by module', function_groups, FUNCTION_STATES)
    legend(svg, 20, 644, [(f'{s}: {d}', c) for s, c, d in FUNCTION_STATES])
    call_groups = [(g, dict(by_group[g])) for g in groups]
    treemap(svg, 690, 232, 390, 400, f'Its {len(calls)} Xbox system calls, by group', call_groups, CALL_STATES)
    legend(svg, 690, 644, [(f'{s}: {d}', c) for s, c, d in CALL_STATES], per_row=1)
    svg.append('</svg>')
    (out_dir / 'progress.svg').write_text('\n'.join(svg) + '\n', encoding='utf-8')

    # --- the tables
    github = cfg.get('github', '')
    md = [f'# {name}: rewrite progress', '',
          f'Generated on {today} by [Any360](https://github.com/GaetanVigner/Any360)\'s `tools/title_progress.py`. '
          f'Built and tested with Any360 {any360}. '
          'What is still missing, step by step: [ROADMAP.md](ROADMAP.md). Every function: '
          '[functions.csv](functions.csv). Counts: [progress.json](progress.json).', '',
          '![Progress](progress.svg)', '',
          '## Where it stands', '',
          '| Axis | Done | Of | Share | Notes |', '|---|---|---|---|---|',
          f'| System calls on `any360::sys` | {call_count["any360"]} | {len(calls)} | '
          f'{percent(call_count["any360"], len(calls))} | {sys_cfg.get("where", "not switched on in this title yet")} |',
          f'| Graphics on `any360::gfx` (GPU features Any360 handles) | {gpu_native} | {len(gpu)} | '
          f'{percent(gpu_native, len(gpu))} | {gfx_cfg.get("where", "not bound in this title yet")} |',
          f'| Host (XEX loader, address space, threads, window, input, audio output) | {host_done} | 2 | '
          f'{percent(host_done, 2)} | ReXGlue\'s host runs the title; Any360 steps 13 and 14 |',
          f'| Game functions rewritten in C++ | {game_native:,} | {game_total:,} | {percent(game_native, game_total)} | '
          f'{game_verified:,} more verified against the original in the sandbox |',
          *([f'| Functions of the studio\'s engine, shared by its titles, rewritten in Any360 | {engine_native:,} | '
             f'{len(engine_rows):,} | {percent(engine_native, len(engine_rows))} | of those recognised so far, not of the '
             'whole engine |'] if engine_rows else []),
          f'| Library functions (SDK, middleware) replaced | {library_native:,} | {len(library_rows):,} | '
          f'{percent(library_native, len(library_rows))} | replaced as units, not decompiled |',
          f'| Middleware functions (third-party physics, AI, scripting, video) | - | {len(middleware_rows):,} | - | kept recompiled or '
          'relinked from the vendor\'s library, not rewritten |',
          f'| Instructions of rewritten functions | {instructions["native"]:,} | {total_instructions:,} | '
          f'{percent(instructions["native"], total_instructions)} | PowerPC instructions of the original |', '']
    md += ['## System calls', '',
           f'The {len(calls)} kernel and XAM functions the title imports, by the group a title switches to '
           '`any360::sys` at once. ' + ' '.join(f'**{s}**: {d}.' for s, _, d in CALL_STATES), '',
           '| Group | ' + ' | '.join(s for s, _, _ in CALL_STATES) + ' | Total |',
           '|---|' + '---|' * (len(CALL_STATES) + 1)]
    for g in groups:
        md.append(f'| {g} | ' + ' | '.join(str(by_group[g].get(s, 0)) for s, _, _ in CALL_STATES)
                  + f' | {sum(by_group[g].values())} |')
    md += ['', '<details><summary>Every call</summary>', '', '| Group | Library | Function | State |', '|---|---|---|---|']
    for g in groups:
        md += [f'| {g} | {c["library"]} | `{c["name"]}` | {c["state"]} |' for c in calls if c['group'] == g]
    md += ['', '</details>', '']
    family = defaultdict(Counter)
    for u in gpu:
        family[u['family']][u['state']] += 1
    md += ['## Graphics', '',
           'What `any360::gfx` handles of the Xbox 360 GPU (the same for every title; a title uses a part of it). '
           + (f'In this title: {gfx_cfg["where"]}.' if gfx_cfg.get('where') else 'Not bound in this title yet.'), '',
           '| Family | Native | Not yet | Total |', '|---|---|---|---|']
    for f_name, counts in sorted(family.items()):
        total = sum(counts.values())
        md.append(f'| {f_name} | {counts.get("native", 0)} | {total - counts.get("native", 0)} | {total} |')
    md += ['', '## Game code', '',
           'Every function of the executable by module (named address ranges; the rest by 1 MB area until symbol '
           'recovery names them). ' + ' '.join(f'**{s}**: {d}.' for s, _, d in FUNCTION_STATES), '',
           '| Module | Kind | Functions | Instructions | Native | Verified | Still recompiled | Native share |',
           '|---|---|---|---|---|---|---|---|']
    for m, v in sorted(modules.items(), key=lambda kv: -kv[1]['instructions']):
        md.append(f'| {m} | {v["kind"]} | {v["functions"]:,} | {v["instructions"]:,} | {v["native"]:,} | '
                  f'{v["verified"]:,} | {v["recompiled"] + v["library"] + v["middleware"]:,} | {percent(v["native"], v["functions"])} |')
    native_rows = [r for r in rows if r['state'] == 'native']
    md += ['', f'<details><summary>The {len(native_rows):,} rewritten functions</summary>', '',
           '| Address | Module | Instructions | Handler | File |', '|---|---|---|---|---|']
    md += [f'| `{r["address"]}` | {r["module"]} | {r["instructions"]} | `{r["handler"] or "-"}` | {r["file"]} |'
           for r in native_rows]
    md += ['', '</details>', '', '## Host', '',
           'Any360\'s own steps towards hosting a title without ReXGlue\'s runtime '
           '([the state of each step](https://github.com/GaetanVigner/Any360/blob/main/docs/SYS_BINDING.md#state-of-each-step)).', '',
           '| Step | What | State |', '|---|---|---|']
    md += [f'| {n} | {what} | {state} |' for n, what, state in steps if n >= 9]
    md.append('')
    (out_dir / 'PROGRESS.md').write_text('\n'.join(md), encoding='utf-8')

    # --- what is missing
    not_on = [c for c in calls if c['state'] != 'any360']
    road = [f'# {name}: roadmap', '',
            f'Generated on {today} with [PROGRESS.md](PROGRESS.md). The rewrite is done when nothing of the Xbox 360 '
            'or of ReXGlue\'s runtime is left under the game: every system call on `any360::sys`, graphics on '
            '`any360::gfx`, Any360 as the host, and the game\'s code as portable C++. Steps are in working order; '
            'each lists what it still needs.', '']
    road += ['## 1. System calls on any360::sys', '']
    if not not_on:
        road += [f'All {len(calls)} imports run on `any360::sys` ({sys_cfg.get("where", "")}).', '']
    else:
        road += [f'{len(calls) - len(not_on)} of {len(calls)} imports run on `any360::sys`; {len(not_on)} do not yet.', '',
                 '| Group | Calls to switch | Opt-in | Ready in Any360 | In Any360, not bound | Missing in Any360 |',
                 '|---|---|---|---|---|---|']
        for g in groups:
            left = [c for c in not_on if c['group'] == g]
            if left:
                opt_in = sum(1 for c in left if c['state'] == 'opt-in')
                ready = sum(1 for c in left if c['state'] == 'ready')
                unbound = sum(1 for c in left if c['state'] == 'unbound')
                road.append(f'| {g} | {len(left)} | {opt_in} | {ready} | {unbound} | {len(left) - opt_in - ready - unbound} |')
        road.append('')
        for g in groups:
            left = [c for c in not_on if c['group'] == g]
            if left:
                road += [f'<details><summary>{g}: {len(left)} calls</summary>', '',
                         ' '.join(f'`{c["name"]}`' + ('' if c['state'] == 'ready' else f' ({c["state"]})') for c in left),
                         '', '</details>', '']
    road += ['## 2. Graphics on any360::gfx', '',
             (f'The title draws through `any360::gfx`: {gfx_cfg["where"]}.' if gfx_cfg.get('bound')
              else 'The title is not bound to `any360::gfx` yet.'), '']
    if gfx_cfg.get('default') is False:
        road += ['Still to do: make it the default renderer (today ReXGlue\'s Xenos emulation is), then drop the '
                 'emulated GPU from the build.', '']
    for item in gfx_cfg.get('todo', []):
        road.append(f'- {item}')
    if gfx_cfg.get('todo'):
        road.append('')
    missing_gpu = [u for u in gpu if u['state'] != 'native']
    road += [f'GPU features `any360::gfx` does not handle yet ({len(missing_gpu)} of {len(gpu)}; none stops this '
             'title today, each is one a title may need):', '',
             '| Family | Features |', '|---|---|']
    for f_name in sorted({u['family'] for u in missing_gpu}):
        road.append(f'| {f_name} | ' + ', '.join(u['name'] for u in missing_gpu if u['family'] == f_name) + ' |')
    road.append('')
    road += ['## 3. Any360 as the host', '',
             'Shared by every title (Any360\'s own roadmap); the title follows once they land.', '',
             '| Any360 step | What | State |', '|---|---|---|']
    road += [f'| {n} | {what} | {state} |' for n, what, state in steps if n >= 11 and not state.startswith('done')]
    road.append('')
    road += ['## 4. Library and middleware code', '']
    libraries = [(m, v) for m, v in modules.items() if v['kind'] == 'library']
    if libraries:
        road += ['SDK code linked into the executable is not decompiled: Any360 provides the same '
                 'service natively and the whole range goes.', '',
                 '| Library range | Functions | Instructions | Replaced | Verified in the sandbox | Left |',
                 '|---|---|---|---|---|---|']
        for m, v in sorted(libraries, key=lambda kv: -kv[1]['instructions']):
            road.append(f'| {m} | {v["functions"]:,} | {v["instructions"]:,} | {v["native"]:,} | {v["verified"]:,} | '
                        f'{v["functions"] - v["native"]:,} |')
    else:
        road += ['No library range is named yet for this title (titles/' + args.title + '/modules.json in Any360): '
                 'the first step is recognising the SDK code (D3D runtime, CRT, audio and video middleware) so it '
                 'is not decompiled as game code.']
    road.append('')
    engines = [(m, v) for m, v in modules.items() if v['kind'] == 'engine']
    if engines:
        road += ['The studio\'s engine, code several of its titles share, is rewritten in Any360 (`layer/engines/`), not in '
                 'the port. These are the functions recognised so far; the rest of the engine still counts as game code.', '',
                 '| Engine | Functions recognised | Instructions | Rewritten in Any360 | Left |', '|---|---|---|---|---|']
        road += [f'| {m} | {v["functions"]:,} | {v["instructions"]:,} | {v["native"]:,} | '
                 f'{v["functions"] - v["native"]:,} |' for m, v in engines] + ['']
    middleware = [(m, v) for m, v in modules.items() if v['kind'] == 'middleware']
    if middleware:
        road += ['Third-party middleware the game links (physics, AI, scripting, video and the like) is neither the game\'s own code nor something '
                 'Any360 provides. It is not rewritten function by function: it stays recompiled, or is replaced by '
                 'the vendor\'s library for the target platform (or an open implementation) once the game\'s code '
                 'around it is portable.', '',
                 '| Middleware | Functions | Instructions |', '|---|---|---|']
        for m, v in sorted(middleware, key=lambda kv: -kv[1]['instructions']):
            road.append(f'| {m} | {v["functions"]:,} | {v["instructions"]:,} |')
        road.append('')
    left_game = game_total - game_native
    road += ['## 5. Game code as portable C++', '',
             f'{left_game:,} of {game_total:,} game functions are still recompiled PowerPC'
             + (f' ({game_verified:,} of them already have a sandbox test to check a rewrite against)'
                if game_verified else '') + '. The list, function '
             'by function, is [functions.csv](functions.csv) (state `recompiled` or `verified`). By module, largest '
             'first:', '',
             '| Module | Functions left | Instructions left | Rewritten | Verified |', '|---|---|---|---|---|']
    for m, v in sorted(modules.items(), key=lambda kv: -(kv[1]['recompiled'] + kv[1]['verified'])):
        if v['kind'] != 'game':
            continue
        left_instructions = sum(r['instructions'] for r in rows if r['module'] == m and r['state'] != 'native')
        road.append(f'| {m} | {v["recompiled"] + v["verified"]:,} | {left_instructions:,} | {v["native"]:,} | '
                    f'{v["verified"]:,} |')
    road += ['', 'Order of work: symbol recovery and library recognition first (they shrink this list), then leaf '
             'functions (no calls: each is checked alone), then their callers, module by module; every rewrite is '
             'bound over the recompiled function and proven equal in the guest sandbox before it replaces it '
             '(Any360\'s `pipeline/any360.py <title> select | decompile | bind | verify`).', '']
    if cfg.get('next'):
        road += ['## 6. This title', ''] + [f'- {item}' for item in cfg['next']] + ['']
    if cfg.get('open'):
        road += ['## Known problems', ''] + [f'- {item}' for item in cfg['open']] + ['']
    (out_dir / 'ROADMAP.md').write_text('\n'.join(road), encoding='utf-8')

    # --- the README's block: the picture and the four axes, between the markers
    readme = args.readme or (Path(cfg['readme']) if cfg.get('readme') else None)
    if readme and readme.exists():
        text = read(readme)
        begin, end = '<!-- progress:begin -->', '<!-- progress:end -->'
        if begin in text and end in text:
            rel = cfg.get('readme_docs', 'docs/progress')
            block = [begin,
                     f'[![{name}: rewrite progress]({rel}/progress.svg)]({rel}/PROGRESS.md)', '',
                     '| | Where it stands |', '|---|---|',
                     f'| **System calls** | {call_count["any360"]} of {len(calls)} on `any360::sys`'
                     + (f', {call_count["opt-in"]} more opt-in (behind a flag, ReXGlue answers them by default)'
                        if call_count['opt-in'] else '')
                     + (f', {call_count["ready"]} more ready in Any360' if call_count['ready'] else '')
                     + (f', {call_count["unbound"]} more in Any360 but not bound yet (ReXGlue answers them)'
                        if call_count['unbound'] else '')
                     + (f', {call_count["stub"]} stubs' if call_count['stub'] else '')
                     + (f', {call_count["runtime"] + call_count["missing"]} not in Any360'
                        if call_count['runtime'] + call_count['missing'] else '')
                     + ' |',
                     '| **Graphics** | ' + (f'`any360::gfx`, a Vulkan renderer handling {gpu_native} of {len(gpu)} Xbox 360 '
                                            'GPU features' + (" (opt-in: ReXGlue's GPU by default)" if gfx_cfg.get('default') is False else '')
                                            if gfx_cfg.get('bound') else "ReXGlue's GPU emulation") + ' |',
                     "| **Host** | ReXGlue's loader, threads and window; Any360's own host is not started |",
                     f'| **Game code** | {game_native:,} of {game_total:,} functions rewritten in C++ '
                     f'({percent(game_native, game_total)})'
                     + (f', {game_verified:,} more verified against the original' if game_verified else '') + ' |',
                     *([f"| **Engine** | the studio's engine, shared by its games: {engine_native:,} of the "
                        f'{len(engine_rows):,} functions recognised so far rewritten in Any360 |'] if engine_rows else []), '',
                     f'Updated {today}, built and tested with Any360 {any360}. Every system call, module and rewritten function: [PROGRESS.md]({rel}/PROGRESS.md). '
                     f'What is missing, step by step: [ROADMAP.md]({rel}/ROADMAP.md). Function by function: '
                     f'[functions.csv]({rel}/functions.csv).',
                     end]
            text = text[:text.index(begin)] + '\n'.join(block) + text[text.index(end) + len(end):]
            if b'\r\n' in readme.read_bytes():
                text = text.replace('\n', '\r\n')
            readme.write_bytes(text.encode('utf-8'))

    print(f'{name}: system calls {call_count["any360"]}/{len(calls)} on any360::sys (+{call_count["opt-in"]} opt-in, {call_count["ready"]} ready, '
          f'{call_count["unbound"]} not bound); '
          f'GPU {gpu_native}/{len(gpu)}{" bound" if gfx_cfg.get("bound") else ""}; functions {len(rows):,}: '
          f'{state_count["native"]} native, {state_count["verified"]} verified, {state_count["library"]} library; '
          f'game code {game_native}/{game_total}; Any360 {any360}; wrote {out_dir}')


if __name__ == '__main__':
    main()
