#!/usr/bin/env python3
"""Which native units the bench title exercises (docs/BENCH_PLAN.md), read from the database and the bench's sources.

  python -I tools/bench_coverage.py                      figures per section
  python -I tools/bench_coverage.py --missing [SECTION]  the natives no scene calls, what titles use most first
  python -I tools/bench_coverage.py --json FILE          every unit: state, scenes, timing, unit bench
  python -I tools/bench_coverage.py --counts FILE...     with the counts of runs (any360_bench --unit-counts FILE, one a scene and variant)

Sections and what they are read from:
- system calls: the names of the kImportNames tables, each used through its enumerator;
- application messages (the database's kind "message", a system call section of their own): the numbers given to the XMsg
  calls;
- library functions: the names of kNativeNames tables, and the xdk:: and lionhead:: functions called directly;
- GPU units: the PM4 packets written, and the shader opcodes, control flow and vertex formats named by the sources or
  by the shader builders of layer/gfx/tests/ucode_encode.h they call;
- CPU instructions: counted only, until one is native.

A unit the database gives as "stub" answers without doing its work: listed apart, never counted as native or exercised.

States: exercised (a call in the sources, or a count of a run), not found (the sources name every unit of this kind
they use, and not this one), cannot tell (the sources give it as a number, or by a function several natives share).
Timing: call (each call timed), group (a batch of calls under one clock pair), packet (time by packet kind), frame
(only the frame's time holds it).
"""
import argparse
import csv
import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXERCISED, NOT_FOUND, CANNOT_TELL = 'exercised', 'not found', 'cannot tell'
STATES = (EXERCISED, NOT_FOUND, CANNOT_TELL)
SYSTEM, LIBRARY, GPU, CPU = 'system calls', 'library functions', 'GPU units', 'CPU instructions'

FILE_SCENES = {'xma_voices': 'xma', 'kernel_calls': 'kernel', 'load_calls': 'load', 'xdk_calls': 'xdk', 'city': 'city'}
FUNCTION_SCENES = ((re.compile(r'Stream|Pack|^SizeOf$'), 'stream'), (re.compile(r'Job|Timer'), 'jobs'))
CALL_SCENES = {'LDIDestroyDecompression': 'stream'}
PACKET, VERTEX, VECTOR = 'command processor', 'vertex formats', 'shader ALU vector'
GPU_SCENES = {
    **dict.fromkeys([(PACKET, name) for name in (
        'INVALIDATE_STATE', 'SET_BIN_SELECT_LO', 'SET_BIN_SELECT_HI', 'SET_BIN_MASK_LO', 'SET_BIN_MASK_HI', 'REG_RMW',
        'IM_LOAD', 'LOAD_ALU_CONSTANT', 'WAIT_REG_MEM')] + [(VERTEX, name) for name in (
            'k_32_32_32_FLOAT', 'k_8_8_8_8', 'k_32_FLOAT', 'k_2_10_10_10', 'k_16_16_16_16', 'k_16_16_FLOAT', 'k_16_16')] +
                    [(VECTOR, 'kMad')], 'gpu'),
    **dict.fromkeys([(PACKET, name) for name in ('EVENT_WRITE_ZPD', 'SET_BIN_MASK', 'SET_BIN_SELECT')], 'msaa'),
}
LIBRARY_SYMBOLS = {
    'D3DResource_AddRef': 'D3dResourceAddRef',
    'D3DResource_Release': 'D3dResourceRelease',
    'D3DResource_GetType': 'D3dResourceType',
    'D3D_TextureDimensions': 'D3dTextureDimensions',
    'D3D_GpuFormatBlock': 'D3dFormatBlock',
    'strlen (words)': 'CrtStrlen',
    'strlen (loop of bytes)': 'CrtStrlen',
    'strcmp (loop of bytes)': 'CrtStrcmp',
}
OBSERVERS = {'unit_counts'}  # sources that name units to count them, not to use them
GENERIC_HANDLERS = {'', 'D3dState', 'KIND', 'FIELD'}
# The packets a system call writes for the title.
PACKETS_OF_CALLS = {'VdSwap': ('XE_SWAP', 'type 2 (no-op)')}
BUILDER_TOKENS = {'CfNop': ('shader control flow', 'kNop')}
NAMED_FAMILIES = {
    'shader ALU vector': re.compile(r'(?<![\w:])(?<!==)(?<!== )(?:\w+::)*AluVectorOpcode::(k\w+)'),
    'shader ALU scalar': re.compile(r'(?<![\w:])(?<!==)(?<!== )(?:\w+::)*AluScalarOpcode::(k\w+)'),
    'shader control flow': re.compile(r'(?<![\w:])(?<!==)(?<!== )(?:\w+::)*ControlFlowOpcode::(k\w+)'),
    'shader fetch': re.compile(r'(?<![\w:])(?<!==)(?<!== )(?:\w+::)*FetchOpcode::(k\w+)'),
    'vertex formats': re.compile(r'(?<![\w:])(?<!==)(?<!== )(?:\w+::)*VertexFormat::(k_\w+)'),
}

COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/', re.S)
TABLE = re.compile(r'\b(kImportNames|kNativeNames)\s*\[[^\]]*\]\s*=\s*\{(.*?)\}\s*;', re.S)
ENUM = re.compile(r'\benum\s+(?:class\s+)?(Import|Native)\b[^{;]*\{(.*?)\}\s*;', re.S)
FUNCTION = re.compile(r'^[A-Za-z_][^\n;=]*?\b(\w+)\([^\n;]*\)\s*(?:const\s*)?\{', re.M)
LIBRARY_CALL = re.compile(r'(?<![\w:])(?:any360::)?(?:xdk|lionhead)::([A-Z]\w*)\s*(?:<[^;(){}]*>)?\(')
WRITTEN_PACKET = re.compile(r'\bType3\(\s*(?:\w+::)*([A-Z][A-Z0-9_]+)')
RAW_PACKET = re.compile(r'3u\s*<<\s*30[^\n;]*?\b0x([0-9A-Fa-f]{2})u?\s*<<\s*8')
MESSAGE = re.compile(r'\bkXMsg(?:InProcessCall|StartIORequest|StartIORequestEx)\s*,\s*\{\s*[^,{}]+,\s*([^,{}]+?)\s*[,}]')

MESSAGE_NAME = re.compile(r'\(0x[0-9A-Fa-f]+\)$')


def scene_of(stem, function, name=''):
    if name in CALL_SCENES:
        return CALL_SCENES[name]
    if stem == 'title':
        return next((scene for pattern, scene in FUNCTION_SCENES if pattern.search(function)), 'city')
    return FILE_SCENES.get(stem, stem)


def enclosing(text):
    starts = [(m.start(), m.group(1)) for m in FUNCTION.finditer(text)]

    def at(position):
        name = ''
        for start, function in starts:
            if start > position:
                break
            name = function
        return name
    return at


def table_uses(sources, table):
    """name -> scenes, of the names of the `table` arrays whose enumerator the sources use (every name, without one)."""
    uses = defaultdict(set)
    enum_name = 'Import' if table == 'kImportNames' else 'Native'
    for path, raw in sources.items():
        text = COMMENT.sub('', raw)
        tables = [m for m in TABLE.finditer(text) if m.group(1) == table]
        if not tables:
            continue
        stem = Path(path).stem
        header = COMMENT.sub('', next((t for p, t in sources.items() if Path(p).name == stem + '.h'), ''))
        enum = next((m for t in (text, header) for m in ENUM.finditer(t) if m.group(1) == enum_name), None)
        names = re.findall(r'"([^"]*)"', tables[0].group(2))
        if enum is None:
            for name in names:
                uses[name].add(scene_of(stem, '', name))
            continue
        enumerators = [e.split('=')[0].strip() for e in enum.group(2).split(',') if e.strip()]
        body = ENUM.sub(lambda m: ' ' * len(m.group(0)), text)
        at = enclosing(body)
        for name, enumerator in zip(names, enumerators):
            for m in re.finditer(rf'\b{re.escape(enumerator)}\b', body):
                uses[name].add(scene_of(stem, at(m.start()), name))
    return dict(uses)


def message_uses(sources):
    """message number -> scenes, of the XMsg calls whose number is written there; and whether one is given another way."""
    uses, unread = defaultdict(set), False
    for path, raw in sources.items():
        for m in MESSAGE.finditer(COMMENT.sub('', raw)):
            if re.fullmatch(r'0[xX][0-9A-Fa-f]+[uU]?|\d+[uU]?', m.group(1)):
                uses[int(m.group(1).rstrip('uU'), 0)].add(scene_of(Path(path).stem, ''))
            else:
                unread = True
    return dict(uses), unread


def library_calls(sources):
    calls = defaultdict(set)
    for path, raw in sources.items():
        for m in LIBRARY_CALL.finditer(COMMENT.sub('', raw)):
            calls[m.group(1)].add(scene_of(Path(path).stem, ''))
    return dict(calls)


def handler_symbol(handler):
    return re.sub(r'(UncheckedNative|Native|OrOriginal)$', '', handler.strip().rsplit('::', 1)[-1])


def library_symbols(names, progress):
    """name -> the functions of layer/xdk or layer/engines that are its native, as far as the database tells."""
    symbols = {name: {LIBRARY_SYMBOLS[name]} for name in names if name in LIBRARY_SYMBOLS}
    for title in progress.get('titles', {}).values():
        for row in title.get('bound', []):
            symbol = handler_symbol(row.get('handler') or '')
            if row.get('name') in names and row['name'] not in LIBRARY_SYMBOLS and symbol not in GENERIC_HANDLERS:
                symbols.setdefault(row['name'], set()).add(symbol)
    return symbols


def builder_bodies(text):
    """The functions and structures of the shader builders' header, by name, with their source."""
    text = COMMENT.sub('', text)
    bodies = {}
    for m in re.finditer(r'^(?:inline\s[^;{}]*?\b(\w+)\s*\([^;{}]*\)|struct\s+(\w+))\s*\{', text, re.M):
        depth, end = 1, m.end()
        while depth and end < len(text):
            depth += {'{': 1, '}': -1}.get(text[end], 0)
            end += 1
        name = m.group(1) or m.group(2)
        bodies[name] = bodies.get(name, '') + text[m.start():end]
    return bodies


def named_units(text):
    return {(family, m.group(1)) for family, pattern in NAMED_FAMILIES.items() for m in pattern.finditer(text)}


def gpu_uses(sources, builders, gpu_rows, system_uses):
    """(family, name) -> scenes, of the packets the sources write and the shader units they name."""
    uses = defaultdict(set)
    packet_of_value = {r['value']: r['name'] for r in gpu_rows
                       if r['family'] == 'command processor' and r.get('value') is not None}
    bodies = builder_bodies(builders)
    called = {}
    for path, raw in sources.items():
        text, stem = COMMENT.sub('', raw), Path(path).stem
        scene = scene_of(stem, '')
        packets = {m.group(1) for m in WRITTEN_PACKET.finditer(text)}
        packets |= {packet_of_value[int(m.group(1), 16)] for m in RAW_PACKET.finditer(text)
                    if int(m.group(1), 16) in packet_of_value}
        if re.search(r'\bType0\(', text):
            packets.add('type 0 (register writes)')
        for name in packets:
            uses[PACKET, name].add(GPU_SCENES.get((PACKET, name), scene))
        for unit in named_units(text):
            uses[unit].add(GPU_SCENES.get(unit, scene))
        for name in bodies:
            if re.search(rf'\b{name}\b\s*[({{ ]', text):
                called.setdefault(name, set()).add(scene)
    pending = list(called)
    while pending:
        name = pending.pop()
        for unit in named_units(bodies[name]) | ({BUILDER_TOKENS[name]} if name in BUILDER_TOKENS else set()):
            uses[unit] |= called[name]
        for other in bodies:
            if other != name and re.search(rf'\b{other}\b', bodies[name]) and not called[name] <= called.get(other, set()):
                called[other] = called.get(other, set()) | called[name]
                pending.append(other)
    for call, packets in PACKETS_OF_CALLS.items():
        for name in packets if call in system_uses else ():
            uses['command processor', name] |= system_uses[call]
    return dict(uses)


def unit(section, group, name, state, scenes=(), timing='', rank=(0, 0), basis='', measured=False):
    return {'id': f'{group}:{name}' if section == GPU else name, 'section': section, 'group': group, 'name': name,
            'state': state, 'scenes': sorted(scenes), 'timing': timing if state == EXERCISED else '',
            'rank': list(rank), 'rank_basis': basis, 'unit_bench': measured}


def coverage(sources, builders, db):
    """Every native unit of `db`, with its state; and the library functions called that no native's name is known for."""
    units = []
    measured = {row['function'] for row in db['functions']}
    system_uses = table_uses(sources, 'kImportNames')
    messages, unread = message_uses(sources)
    for row in db['system_calls']:
        if row['any360'] != 'native':
            continue
        is_message = row.get('kind') == 'message'
        scenes = messages.get(row['ordinal'], ()) if is_message else system_uses.get(row['name'], ())
        state = EXERCISED if scenes else CANNOT_TELL if is_message and unread else NOT_FOUND
        units.append(unit(SYSTEM, row['group'], row['name'], state, scenes, 'call',
                          (len(row['titles']), sum(row['sites'].values())), 'titles importing it, call sites',
                          row['name'] in measured))

    natives = {row['name']: row for row in db['xdk'] if row['any360'] == 'native'}
    aliases = {row['name']: row.get('perf', []) for row in db['xdk_seed'].get('functions', [])}
    named, calls = table_uses(sources, 'kNativeNames'), library_calls(sources)
    symbols = library_symbols(natives, db['library_progress'])
    owners = Counter(s for names in symbols.values() for s in names)
    unattributed = sorted(set(calls) - set(owners))
    for name, row in natives.items():
        made = symbols.get(name, set()) & set(calls)
        own = {s for s in made if owners[s] == 1}
        scenes = set(named.get(name, ())).union(*(calls[s] for s in own))
        state = (EXERCISED if scenes else CANNOT_TELL if made or (unattributed and name not in symbols) else NOT_FOUND)
        rate = db['call_rates'].get(name, 0)
        units.append(unit(LIBRARY, row['library'], name, state, scenes, 'call' if name in named else 'group',
                          (rate, len(row.get('titles', {}))), 'measured calls a second, titles holding it',
                          name in measured or any(p in measured for p in aliases.get(name, ()))))

    uses = gpu_uses(sources, builders, db['gpu'], system_uses)
    for row in db['gpu']:
        if row['state'] != 'native':
            continue
        family, name = row['family'], row['name']
        scenes = uses.get((family, name), ())
        known = family == 'command processor' or family in NAMED_FAMILIES
        counts = db['gpu_usage'].get('units', {}).get(row['id'], {})
        units.append(unit(GPU, family, name, EXERCISED if scenes else NOT_FOUND if known else CANNOT_TELL, scenes,
                          'packet' if family == 'command processor' else 'frame',
                          (sum(counts.values()), len(counts)), 'uses in the captures, titles using it'))

    for row in db['instructions']:
        if row['any360'] == 'native':
            units.append(unit(CPU, row['family'], row['mnemonic'], NOT_FOUND, rank=(sum(row['titles'].values()), len(row['titles'])),
                              basis='occurrences in the titles, titles holding it'))
    return units, unattributed


def run_of(values):
    """(scene, samples, hdr, memexport): a scene's variants write different command streams, so each is a run of its own."""
    scene = values.get('scene', 'city')
    return (scene, int(values.get('samples', 1)), int(values.get('hdr', 0)), int(values.get('memexport', 0)))


def expected_runs(texts):
    """The runs the expected files (bench/expected) are of: every scene and variant."""
    return {run_of(dict(line.split(None, 1) for line in text.splitlines() if len(line.split(None, 1)) == 2)) for text in texts}


def apply_counts(units, runs, gpu_rows, known):
    """The counts of `runs` (any360_bench --unit-counts) over the static reading; `known`: every run there is
    (expected_runs). A counted unit is exercised by the scenes that counted it. One that was not counted, of a family a
    run counts whole or a system call, is no longer exercised by a scene once all its variants ran, and is not found
    instead of cannot tell once every known run ran. A library function is judged by the scenes whose `functions` ({name:
    the calls its native took}) name it: with none taken it is not exercised. Returns the unknown names."""
    ids = {f"{r['family']}#{r['value']}": r['id'] for r in gpu_rows if r.get('value') is not None and r['name'] not in ('kD24S8', 'kD24FS8')}
    counted, taken, ran, whole = defaultdict(set), defaultdict(dict), set(), set()
    for run in runs:
        ran.add(run_of(run))
        whole |= set(run['families'])
        for name, n in run['counts'].items():
            if n:
                counted[ids.get(name, name)].add(run['scene'])
        for name, n in run.get('functions', {}).items():
            taken[name][run['scene']] = taken[name].get(run['scene'], 0) + n
    complete = {run[0] for run in ran} - {run[0] for run in known - ran}
    for u in units:
        if u['section'] == LIBRARY:
            if u['name'] not in taken:
                continue
            calls = taken[u['name']]
            made = (set(u['scenes']) - set(calls)) | {scene for scene, n in calls.items() if n}
        # The type 0 and 2 packets and the messages have no counter of their own.
        elif u['name'].startswith('type ') or MESSAGE_NAME.search(u['name']) or (u['section'] != SYSTEM and u['group'] not in whole):
            continue
        else:
            made = counted.get(u['id'], set()) | (set(u['scenes']) - complete)
            if not made and u['state'] == CANNOT_TELL and known - ran:
                continue
        u['state'], u['scenes'] = (EXERCISED if made else NOT_FOUND), sorted(made)
        u['timing'] = (u['timing'] or 'frame') if made else ''
    return sorted((set(counted) | set(taken)) - {u['id'] for u in units})


def summary(units):
    lines = []
    for section in (GPU, LIBRARY, SYSTEM, CPU):
        rows = [u for u in units if u['section'] == section]
        for group in ['all'] + sorted({u['group'] for u in rows}):
            part = [u for u in rows if group in ('all', u['group'])]
            states = Counter(u['state'] for u in part)
            timing = Counter(u['timing'] for u in part if u['timing'])
            lines.append(f'{section}, {group}: {len(part)} native; ' + ', '.join(f'{states[s]} {s}' for s in STATES) +
                         (f"; timed: {', '.join(f'{n} by {t}' for t, n in sorted(timing.items()))}" if timing else '') +
                         (f"; {sum(u['unit_bench'] for u in part)} with a unit bench" if section in (SYSTEM, LIBRARY) else ''))
        if section == SYSTEM:
            part = [u for u in rows if u['rank'][0]]
            lines.append(f'{section}, imported by a known title: {len(part)} native; '
                         f"{sum(u['state'] == EXERCISED for u in part)} {EXERCISED}")
    return lines


def stubs(db, sources):
    """The units the database gives as stubs, by section, each with the scenes that call it all the same."""
    uses, (messages, _) = table_uses(sources, 'kImportNames'), message_uses(sources)
    rows = [(SYSTEM, r['name'], messages.get(r['ordinal'], ()) if r.get('kind') == 'message' else uses.get(r['name'], ()))
            for r in db['system_calls'] if r['any360'] == 'stub']
    rows += [(LIBRARY, r['name'], ()) for r in db['xdk'] if r['any360'] == 'stub']
    rows += [(GPU, r['name'], ()) for r in db['gpu'] if r['state'] == 'stub']
    return [f"{section}, stub: {name}" + (f" (called by {', '.join(sorted(scenes))}: not counted)" if scenes else '')
            for section, name, scenes in rows]


def missing(units, section=None):
    rows = [u for u in units if u['state'] != EXERCISED and section in (None, u['section'])]
    return sorted(rows, key=lambda u: (u['section'], [-r for r in u['rank']], u['name']))


def call_rates(titles):
    """The highest calls a second a title's profile measured, by library function name."""
    rates = {}
    for path in sorted(titles.glob('*/hot_functions.csv')):
        with path.open(encoding='utf-8-sig', newline='') as f:
            for row in csv.DictReader(f):
                if row.get('name') and row.get('calls_per_s'):
                    rates[row['name']] = max(rates.get(row['name'], 0.0), float(row['calls_per_s']))
    return rates


def load(root=ROOT):
    def read(path):
        return json.loads((root / path).read_text(encoding='utf-8-sig'))
    db = {name: read(f'db/{name}.json') for name in
          ('system_calls', 'xdk', 'xdk_seed', 'gpu', 'gpu_usage', 'instructions', 'library_progress')}
    db['functions'] = read('docs/perf/functions.json')
    db['call_rates'] = call_rates(root / 'titles')
    sources = {p.name: p.read_text(encoding='utf-8-sig') for p in sorted((root / 'bench' / 'src').iterdir())
               if p.suffix in ('.cpp', '.h') and p.stem not in OBSERVERS}
    builders = (root / 'layer/gfx/tests/ucode_encode.h').read_text(encoding='utf-8-sig')
    return sources, builders, db


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--missing', nargs='?', const='all', choices=('all', SYSTEM, LIBRARY, GPU, CPU))
    parser.add_argument('--json', type=Path)
    parser.add_argument('--counts', type=Path, nargs='+')
    args = parser.parse_args()
    sources, builders, db = load()
    units, unattributed = coverage(sources, builders, db)
    if args.counts:
        runs = [json.loads(path.read_text(encoding='utf-8-sig')) for path in args.counts]
        expected = [p.read_text(encoding='utf-8-sig') for p in sorted((ROOT / 'bench' / 'expected').glob('*.txt'))]
        unknown = apply_counts(units, runs, db['gpu'], expected_runs(expected))
        if unknown:
            print(f'counted, not a native unit of the database: {", ".join(unknown)}')
    if args.json:
        args.json.write_text(json.dumps(units, indent=1, ensure_ascii=False) + '\n', encoding='utf-8')
    if args.missing:
        for u in missing(units, None if args.missing == 'all' else args.missing):
            print(f"{u['section']}\t{u['group']}\t{u['name']}\t{u['state']}\t{u['rank'][0]:g}\t{u['rank'][1]:g}\t{u['rank_basis']}")
    else:
        print('\n'.join(summary(units) + stubs(db, sources)))
    if unattributed:
        print(f'library functions the bench calls that no native of the database is known by: {", ".join(unattributed)}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
