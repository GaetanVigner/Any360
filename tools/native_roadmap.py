#!/usr/bin/env python3
"""Roadmap of everything not yet native in Any360, most called first: docs/ROADMAP.md and db/roadmap.json.

A unit is anything the progress page counts: a system call, a CPU instruction id, a named XDK library function, a GPU
unit. One that runs through ReXGlue (state `reference` / `handled`) counts as not native, the same as one that runs
nowhere (`missing`, `stub`, `todo`). Each unit is ranked by how often titles use it:
- measured, where a run counted it: a GPU unit by its uses in the reference captures (db/gpu_usage.json, made by
  `--features <dir>` from `gfx_replay <capture> --features` outputs), an XDK function by its calls a second in a title's
  function profile (titles/<title>/hot_functions.csv);
- static otherwise: an instruction id by its occurrences in the titles' recompiled code (db/instructions.json), an XDK
  function by its call sites in the recompiled code of the title that has it, a system call by its call sites.
Areas are ordered by their total use; within an area, units by their own.

The page opens with one tracked list: every square of the progress page that is not native yet, in batches, one row
a batch, in the order the work goes (BATCH_ORDER). Owners, "done when" and the rule of each batch come from the
hand-kept db/roadmap_owners.json; the counts come from db/ and add up to docs/progress.json's shares.

  python -I tools/native_roadmap.py [--features <dir of gfx_replay --features outputs named <title>-<n>.txt>]
"""
import argparse
import csv
import json
import re
from collections import Counter, defaultdict
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import gpu_units  # noqa: E402
import inventory  # noqa: E402
import library_progress  # noqa: E402
import ppc_translate  # noqa: E402
import progress_page  # noqa: E402
DB = ROOT / 'db'
TITLES = ROOT / 'titles'

NOT_NATIVE_INSTRUCTION = {'handled': 'reference', 'missing': 'missing'}
TRANSLATED = 'translated, tested and benched (not run in a title)'
UNKNOWN_CASE = 'translated, tested and benched; an undefined case unknown'
DECODED = ', decoded by the translator'
CALL = re.compile(r'sub_(?<!\wsub_)([0-9A-F]{8})\(')  # \bsub_..., but starting with text: 10x faster to search
TEXTURE = re.compile(r'^feature: (?:ps|vs) texture format (\d+) .* x(\d+)$')
RESOLVE_FORMAT = re.compile(r'^feature: resolve source \d+ msaa \d+ dest format (\d+) .* x(\d+)$')
VERTEX = re.compile(r'^feature: vertex format (\d+) x(\d+)$')
PRIMITIVE = re.compile(r'^feature: draw mode \d+ msaa \d+ prim (\d+) source \d+ x(\d+)$')
TESSELLATION = re.compile(r'^feature: .*tessellat.* x(\d+)$')
PACKET = re.compile(r'^\s+(\d+)\s+([A-Z_0-9]+)$')

OWNERS = {
    'CPU instructions': 'this toolkit: an Any360 translator from the XEX\'s PowerPC words (layer/cpu)',
    'XDK library functions': 'the title\'s D3D / library natives (any360::gfx, layer/xdk), bound from the title repository',
    'GPU units': 'the GPU sessions (any360::gfx)',
    'System calls': 'any360::sys',
}


def load(path, default=None):
    return json.loads(path.read_text(encoding='utf-8')) if path.exists() else default


def merge_gpu_usage(old, new):
    """The titles of `new` replace their own counts in `old`; the other titles' counts stay."""
    replaced = set(new['titles'])
    units = defaultdict(dict)
    for unit, by_title in old.get('units', {}).items():
        for title, uses in by_title.items():
            if title not in replaced:
                units[unit][title] = uses
    for unit, by_title in new['units'].items():
        units[unit].update(by_title)
    titles = sorted((set(old.get('titles', [])) - replaced) | replaced)
    return {'_comment': new['_comment'], 'titles': titles,
            'units': {k: dict(sorted(v.items())) for k, v in sorted(units.items()) if v}}


def gpu_usage_from_features(folder):
    """{gpu id: {title: uses}} from gfx_replay --features outputs named <title>-<n>.txt."""
    gpu = load(DB / 'gpu.json', [])
    by_value = defaultdict(dict)
    for unit in gpu:
        if unit.get('value') is not None:
            by_value[unit['family']][unit['value']] = unit['id']
    by_name = {unit['name']: unit['id'] for unit in gpu}
    usage = defaultdict(Counter)
    for path in sorted(Path(folder).glob('*.txt')):
        title = path.stem.rsplit('-', 1)[0]
        in_packets = False
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('gfx_replay: PM4 packets executed'):
                in_packets = True
                continue
            if in_packets:
                m = PACKET.match(line)
                if not m:
                    in_packets = False
                elif m.group(2) in by_name:
                    usage[by_name[m.group(2)]][title] += int(m.group(1))
                continue
            for pattern, family in ((TEXTURE, 'texture formats'), (RESOLVE_FORMAT, 'texture formats'),
                                    (VERTEX, 'vertex formats'), (PRIMITIVE, 'primitive types')):
                m = pattern.match(line)
                if m and int(m.group(1)) in by_value[family]:
                    unit = by_value[family][int(m.group(1))]
                    # A resolve's destination format is not a use of the texture format: a dest format field left at
                    # 0 is not a sampled k_1_REVERSE. Only fetches, vertex formats and primitives source a grey unit.
                    if pattern is RESOLVE_FORMAT and unit in gpu_units.NO_SOURCE:
                        continue
                    usage[unit][title] += int(m.group(2))
            m = TESSELLATION.match(line)
            if m and 'tessellation' in by_name:
                usage[by_name['tessellation']][title] += int(m.group(1))
    captures = sorted({p.stem.rsplit('-', 1)[0] for p in Path(folder).glob('*.txt')})
    return {'_comment': 'Uses of each GPU unit in the reference captures (gfx_replay --features), by title. Made by '
                        'tools/native_roadmap.py --features (each run replaces the counts of the titles it has outputs for); counts only.',
            'titles': captures, 'units': {k: dict(v) for k, v in sorted(usage.items())}}


def call_sites(generated):
    """{address: calls of sub_<address>} of every function a title's recompiled code calls, in one reading of it."""
    count = Counter()
    for path in inventory.generated_files(generated, '*_recomp.*.cpp'):
        count.update(CALL.findall(path.read_text(encoding='utf-8', errors='replace')))
    return count


def profile_calls():
    """{title: {address: calls a second}} from the titles' function profiles."""
    out = {}
    for path in TITLES.glob('*/hot_functions.csv'):
        with path.open(encoding='utf-8') as f:
            out[path.parent.name] = {row['address'].upper(): float(row['calls_per_s'] or 0) for row in csv.DictReader(f)}
    return out


def areas():
    pipelines = {p.parent.name: load(p) for p in TITLES.glob('*/pipeline.json')}
    generated = {t: p['generated'] for t, p in pipelines.items()
                 if p.get('generated') and all(d.exists() for d in inventory.generated_dirs(p['generated']))}
    calls = {t: call_sites(folders) for t, folders in generated.items()}
    profiles = profile_calls()
    out = []

    units = []
    for i in load(DB / 'instructions.json', []):
        if i['any360'] in ('native', 'not_xenon'):  # not_xenon: another processor's, nothing to translate
            continue
        uses = sum(i['titles'].values())
        state = NOT_NATIVE_INSTRUCTION[i['reference']]
        if i['any360'] == 'translated':
            state = TRANSLATED
        elif i['any360'] == 'translated_unknown':
            state = UNKNOWN_CASE
        elif ppc_translate.COVERED.fullmatch(i['mnemonic']):
            state += DECODED
        units.append({'id': i['mnemonic'], 'family': i['family'], 'state': state,
                      'uses': uses, 'source': 'static occurrences' if uses else 'unused', 'titles': i['titles']})
    out.append(('CPU instructions', units))

    units = []
    for x in load(DB / 'xdk.json', []):
        if x['any360'] in ('native', 'title_code'):
            continue
        measured, static, titles = 0.0, 0, {}
        for title, address in x['titles'].items():
            a = address[2:].upper() if address.startswith('0x') else address.upper()
            if a in profiles.get(title, {}):
                measured += profiles[title][a]
            sites = calls[title][a] if title in calls else 0
            static += sites
            titles[title] = sites
        units.append({'id': x['name'], 'family': x['library'], 'state': 'missing', 'uses': measured or static,
                      'source': 'calls a second (profile)' if measured else 'static call sites' if static else 'unused',
                      'titles': titles})
    out.append(('XDK library functions', units))

    usage = load(DB / 'gpu_usage.json', {'units': {}})['units']
    units = []
    for g in load(DB / 'gpu.json', []):
        if g['state'] in ('native', 'nosource'):
            continue
        titles = usage.get(g['id'], {})
        uses = sum(titles.values())
        units.append({'id': g['name'], 'family': g['family'], 'state': g['state'], 'uses': uses,
                      'source': 'uses in the reference captures' if uses else 'unused in the reference captures',
                      'titles': titles})
    out.append(('GPU units', units))

    sort = {x['name']: x['bucket'] for x in load(DB / 'sys_stub_sort.json', {'exports': []})['exports']}
    units = []
    for s in load(DB / 'system_calls.json', []):
        if s['any360'] == 'native':
            continue
        uses = sum(s['sites'].values()) if s['sites'] else 0
        state = s['any360'] if s['any360'] in ('stub', 'uncertain') else 'reference' if s['reference'] == 'implemented' else s['reference']
        units.append({'id': s['name'], 'family': s['group'], 'state': state, 'uses': uses,
                      'source': 'static call sites' if uses else 'imported by no known title',
                      'titles': s['sites'] or {}, 'evidence': sort.get(s['name'], '')})
    out.append(('System calls', units))

    for _, units in out:
        units.sort(key=lambda u: (-u['uses'], u['id']))
    out.sort(key=lambda area: -sum(u['uses'] for u in area[1] if 'calls a second' not in u['source']))
    return out


SECTIONS = ('system calls', 'instructions', 'xdk', 'gpu')
BATCH_ORDER = ('xdk', 'cpu-used', 'gpu', 'syscalls-used', 'network', 'syscalls-unused', 'cpu-unused')
LIBRARY_ORDER = {'xboxkrnl': 0, 'xam': 1, 'crt': 2, 'xbdm': 3}


def progress_state(section, row):
    """The state a unit is drawn with on the progress page (tools/progress_page.py), and whether it counts as done."""
    if section == 'system calls':
        state = progress_page.call_state(row)
        return state, state in ('native', 'ported')
    if section == 'instructions':
        state = progress_page.instruction_state(row)
        return state, state == 'native'
    if section == 'xdk':
        return row['any360'], row['any360'] in ('native', 'ported')
    return row['state'], row['state'] == 'native'


def in_network(row, network):
    """Whether a system call belongs to the network layer (db/roadmap_owners.json "network")."""
    return (f"{row['library']} {row['group']}" in network.get('groups', ())
            or any(row['name'].startswith(p) for p in network.get('name_prefixes', ())))


def batch_kind(section, row, network=None):
    """The batch kind a unit of a section falls in, or None for a square the progress page leaves out of its share."""
    if section == 'system calls' and network and in_network(row, network):
        return 'network'
    if section == 'xdk':
        return None if row['any360'] == 'title_code' else 'xdk'
    if section == 'gpu':
        return None if row['state'] == 'nosource' else 'gpu'
    if section == 'instructions':
        return 'cpu-used' if row['titles'] else 'cpu-unused'
    if section == 'system calls':
        return 'syscalls-used' if row['titles'] else 'syscalls-unused'
    return None


def batch_key(section, row, network=None):
    kind = batch_kind(section, row, network)
    if kind == 'syscalls-unused':
        return kind, f"{row['library']} {row['group']}"
    if kind == 'cpu-unused':
        return kind, row['family']
    return kind, ''


BATCH_TITLES = {'xdk': 'XDK library functions', 'cpu-used': 'CPU instructions used by a known title',
                'gpu': 'GPU units', 'syscalls-used': 'System calls imported by a known title',
                'network': 'Network layer: online play (sessions, matchmaking, QoS, presence) through Any360\'s own server; '
                           'system link on a real local network',
                'syscalls-unused': 'System calls imported by no known title: {}',
                'cpu-unused': 'CPU instructions used by no known title: {}'}


def tracked_batches(db, owners, profiles=None, gpu_usage=None):
    """The tracked list: one dict a batch, in work order, and the progress page's share of each section.

    db: {section: rows} with the four sections of SECTIONS. Raises when a unit falls in no batch or a batch kind has
    no owner entry."""
    profiles = profiles or {}
    gpu_usage = gpu_usage or {}
    groups = defaultdict(list)
    shares = {}
    for section in SECTIONS:
        done = total = 0
        for row in db[section]:
            state, is_done = progress_state(section, row)
            kind, sub = batch_key(section, row, owners.get('network'))
            if kind is None:
                if (section, state) in (('gpu', 'nosource'), ('xdk', 'title_code')):
                    continue
                raise ValueError(f'{section} unit {row} falls in no batch')
            groups[(kind, sub)].append((section, row, state, is_done))
            total += 1
            done += is_done
        shares[section] = {'done': done, 'total': total, 'share': progress_page.pct(done, total)}
    offline = owners.get('offline', {})
    offline_groups = set(offline.get('groups', []))
    out = []
    for (kind, sub), units in groups.items():
        if kind not in owners['batches']:
            raise ValueError(f'batch kind {kind} has no entry in db/roadmap_owners.json')
        entry = owners['batches'][kind]
        left = [u for u in units if not u[3]]
        states = Counter(u[2] for u in units)
        if kind == 'xdk':
            measured = any(any((a[2:] if a.startswith('0x') else a).upper() in profiles.get(title, {})
                               for title, a in r['titles'].items()) for _, r, _, d in left)
            source = 'measured calls (profiles)' if measured else 'static (call sites)'
        elif kind == 'gpu':
            source = 'measured uses (captures)' if any(gpu_usage.get(r['id']) for _, r, _, d in left) else 'static'
        elif kind in ('cpu-used', 'syscalls-used', 'network'):
            source = 'static (occurrences)' if kind == 'cpu-used' else 'static (imports)'
        else:
            source = 'none (unused)'
        done_when = entry['done_when']
        hit = sorted({f"{r['library']} {r['group']}" for s, r, _, d in left if s == 'system calls'} & offline_groups)
        if hit and offline.get('done_when'):
            done_when = (offline['done_when'] if kind == 'syscalls-unused'
                         else f"{done_when}; {', '.join(hit)}: {offline['done_when']}")
        if kind == 'syscalls-unused':
            library = sub.split(' ', 1)[0]
            order_key = (LIBRARY_ORDER.get(library, 9), -len(left), sub)
        else:
            order_key = (-len(left), sub)
        out.append({'kind': kind, 'batch': BATCH_TITLES[kind].format(sub), 'left': len(left), 'total': len(units),
                    'states': dict(sorted(states.items(), key=lambda kv: -kv[1])), 'note': entry.get('state', ''),
                    'source': source,
                    'owner': entry['owner'], 'done_when': done_when, 'rule': entry['rule'], '_order': order_key})
    out.sort(key=lambda b: (BATCH_ORDER.index(b['kind']), b['_order']))
    for n, b in enumerate(out, 1):
        b['order'] = n
        del b['_order']
    return out, shares


def tracked_db():
    return {'system calls': load(DB / 'system_calls.json', []), 'instructions': load(DB / 'instructions.json', []),
            'xdk': load(DB / 'xdk.json', []), 'gpu': load(DB / 'gpu.json', [])}


SECTION_NAMES = {'system calls': 'System calls', 'instructions': 'CPU instructions', 'xdk': 'XDK library functions',
                 'gpu': 'GPU (Xenos)'}


def tracked_section(batches, shares):
    md = ['## Tracked list: every square not native yet', '',
          'Goal: every square of the progress page that is not native (purple, yellow or red) becomes native, in the '
          'four sections. One row a batch, in work order; the counts come from db/ (the progress page\'s states), '
          'the owners, "done when" and rules from `db/roadmap_owners.json`. GPU units without a source (grey) are '
          'left out, as on the progress page.', '',
          '| section | native | total | share (progress.json) |', '|---|---:|---:|---:|']
    for section in SECTIONS:
        s = shares[section]
        md.append(f"| {SECTION_NAMES[section]} | {s['done']:,} | {s['total']:,} | {s['share']} |")
    md += ['', '| order | batch | squares left / total | state | ranking source | owner | done when | rule |',
           '|---:|---|---:|---|---|---|---|---|']
    for b in batches:
        states = ', '.join(f'{k} {v:,}' for k, v in b['states'].items())
        if b['note']:
            states = f"{b['note']}: {states}"
        md.append(f"| {b['order']} | {b['batch']} | {b['left']:,} / {b['total']:,} | {states} | {b['source']} | "
                  f"{b['owner']} | {b['done_when']} | {b['rule']} |")
    return md


LEFT_OUT = (('no_address', 'with no address known in the title (not linked, or not recognised yet)'),
            ('not_recorded', 'outside its platform library ranges (binds there are not recorded)'),
            ('wrong', 'wrong for it'), ('slower', 'measured slower there'))


def ready_line(name, title):
    """A title's ready natives by proof state, what is left out of them, and its note."""
    ready = title.get('ready', [])
    line = f'- **{name}** ({len(ready)}).'
    for label, proven in (('Proven', True), ('To prove', False)):
        listed = [e['name'] for e in ready if e['proven'] is proven]
        if listed:
            line += f' {label} ({len(listed)}): {", ".join(listed)}.'
    left = title.get('ready_left_out', {})
    if left:
        line += ' Not listed: ' + '; '.join(f'{left[k]} {what}' for k, what in LEFT_OUT if left.get(k)) + '.'
    if title.get('note'):
        line += ' ' + title['note']
    return line


def platform_functions_section():
    """The Xbox platform functions of each title, ported and remaining by category (db/platform_functions.json)."""
    data = load(DB / 'platform_functions.json')
    if not data:
        return []
    titles = data['titles']
    names = list(titles)
    md = ['', '## Xbox platform functions by title', '',
          f'Counted on {data["date"]}: what each title imports or links from the Xbox platform, not the game\'s own '
          'code nor its middleware. Each cell is ported / in the title (ported: bound to a native of Any360 in the '
          'title\'s port, read from its sources by `tools/library_progress.py --refresh`), with in brackets how many '
          'of the ported ones are 100x their original or proved at their theoretical limit (docs/perf/README.md). '
          'A function a port binds to its own decompiled copy is not ported: Any360\'s shared native is to replace '
          'it. Titles marked ~ have no `modules.json` yet: their library ranges come from landmarks matched against '
          'the other titles, +-10-20%. Source: `db/platform_functions.json`, `db/library_progress.json`.', '']
    md += library_progress.table()
    middleware = library_progress.middleware_table()
    if len(middleware) > 2:
        md += ['', 'Third-party middleware the titles link, functions by title (its ranges in each `modules.json`; '
               'not platform code, so outside the counts above). A middleware several titles share is decompiled '
               'once, not per title: docs/perf/archive/2026-12-22-middleware-recognition/NOTES.md ranks them.', '']
        md += middleware
    md += ['', 'System calls are done on every title; the XDK libraries the titles link (D3D runtime first, then the '
           'CRT, XAPI and audio) are what remains. Cheapest next steps: functions Any360 already has native but a '
           'title does not bind yet, each bound after its in-game check (docs/NATIVE_FUNCTIONS.md). Made by '
           '`tools/library_progress.py` from `db/natives.json` and the binds read on the day above, so a bind a port '
           'made since still shows. **proven**: a proof in that title on the native\'s code as it is; **to prove**: '
           'it needs a verify run there.', '']
    for n in names:
        md.append(ready_line(n, titles[n]))
    md += ['', 'Counted apart from "ready" and from what remains:', '',
           '- **covered**: native in Any360 inside a parent the title binds natively (its helpers, done by the parent '
           'itself); the function\'s own code runs only when that parent declines a call. Nothing to bind.',
           '- **waiting on frame pacing**: native in Any360, held back because binding it changes how the title waits '
           'on the GPU; it waits on the owner of frame pacing.',
           '- **not worth binding**: native in Any360, checked right, measured without a gain (1x or slower) as a '
           'host routine: bound in no title.', '']
    for key, label in (('covered', 'covered'), ('pacing', 'waiting on frame pacing'),
                       ('not_worth', 'not worth binding')):
        for n in names:
            entry = titles[n].get(key)
            if not entry:
                continue
            if key == 'pacing':
                listed = ', '.join(entry['functions']) + f' (owner: {entry["owner"]})'
                count = len(entry['functions'])
            elif key == 'not_worth':
                listed = ', '.join(f'{e["name"]} ({e["why"]})' for e in entry)
                count = len(entry)
            else:
                listed = ', '.join(entry)
                count = len(entry)
            md.append(f'- {n}, {label} ({count}): {listed}.')
    return md


def write(result, tracked=None):
    data = {'_comment': 'Every unit not yet native, by area, most used first. Made by tools/native_roadmap.py.',
            'areas': [{'area': name, 'owner': OWNERS[name], 'units': units} for name, units in result]}
    (DB / 'roadmap.json').write_text(json.dumps(data, indent=0, separators=(',', ':')) + '\n', encoding='utf-8')

    md = ['# Roadmap: what is not native yet, most called first', '',
          'Generated by `tools/native_roadmap.py`. A unit that runs through ReXGlue (`reference`) is not native, the '
          'same as one that runs nowhere (`missing`, `stub`). Each is ranked by its use in the known titles: measured '
          'where a run counted it, static otherwise; the `source` column says which. Areas are ordered by their total '
          'use. Rules: CLAUDE.md (Doing the work).', '',
          '| area | not native | of which reference | used by a title | total use | owner |',
          '|---|---:|---:|---:|---:|---|']
    if tracked:
        md[3:3] = [''] + tracked_section(*tracked) + ['', '## Not native yet, by area']
    for name, units in result:
        used = [u for u in units if u['uses']]
        md.append(f'| {name} | {len(units)} | {sum(1 for u in units if u["state"].startswith("reference"))} | {len(used)} | '
                  f'{sum(u["uses"] for u in used):,.0f} | {OWNERS[name]} |')
    md += platform_functions_section()
    for name, units in result:
        used = [u for u in units if u['uses']]
        unused = [u for u in units if not u['uses']]
        md += ['', f'## {name}', '', f'{len(units)} not native, {len(used)} used by a known title. Owner: {OWNERS[name]}.',
               '']
        translated = [u for u in used if u['state'] in (TRANSLATED, UNKNOWN_CASE) or u['state'].endswith(DECODED)]
        if translated:
            share = sum(u['uses'] for u in translated) / sum(u['uses'] for u in used)
            md += [f'Any360\'s translator (`tools/ppc_translate.py`, [CPU.md](CPU.md)) decodes {len(translated)} of them '
                   f'({100 * share:.1f}% of the occurrences); {sum(1 for u in translated if u["state"] == TRANSLATED)} are in the state '
                   '`translated`: unit-tested, benched, no known difference from the console (`tools/cpu_tested.py`); '
                   f'{sum(1 for u in translated if u["state"] == UNKNOWN_CASE)} more have only a result the manuals leave '
                   'undefined: nothing to code, and not counted. A function is translated only when '
                   'all its instructions and callees are, a smaller share of the titles\' code (CPU.md gives it by '
                   'title). No title runs translated code yet, so none is native.', '']
        if used:
            total = sum(u['uses'] for u in used)
            md += ['| rank | unit | family | state | use | share | cumulative | source | by title |',
                   '|---:|---|---|---|---:|---:|---:|---|---|']
            running = 0.0
            for rank, u in enumerate(used, 1):
                running += u['uses']
                titles = ', '.join(f'{t} {v:,.0f}' for t, v in sorted(u['titles'].items()) if v)
                md.append(f'| {rank} | {u["id"]} | {u["family"]} | {u["state"]} | {u["uses"]:,.0f} | '
                          f'{100 * u["uses"] / total:.2f}% | {100 * running / total:.1f}% | {u["source"]} | {titles} |')
        if unused:
            by_family = Counter((u['family'], u['state']) for u in unused)
            md += ['', f'Not used by any known title ({len(unused)}), by family and state: ' +
                   ', '.join(f'{f} ({s}) {n}' for (f, s), n in sorted(by_family.items(), key=lambda kv: -kv[1])) + '.',
                   'The full list is in db/roadmap.json.']
    (ROOT / 'docs' / 'ROADMAP.md').write_text('\n'.join(md) + '\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--features', type=Path, help='a folder of gfx_replay --features outputs, <title>-<n>.txt')
    args = parser.parse_args()
    if args.features:
        merged = merge_gpu_usage(load(DB / 'gpu_usage.json', {}), gpu_usage_from_features(args.features))
        (DB / 'gpu_usage.json').write_text(json.dumps(merged, indent=1) + '\n', encoding='utf-8')
    owners = load(DB / 'roadmap_owners.json')
    tracked = tracked_batches(tracked_db(), owners, profile_calls(), load(DB / 'gpu_usage.json', {'units': {}})['units'])
    result = areas()
    write(result, tracked)
    print('roadmap: ' + '; '.join(f'{name} {len(units)} not native, {sum(1 for u in units if u["uses"])} used'
                                  for name, units in result))


if __name__ == '__main__':
    main()
