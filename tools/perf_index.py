#!/usr/bin/env python3
"""Index of every function measured in docs/perf/archive, by name: its latest time, bytes and allocations a call.

Reads the bench outputs kept in the archive folders (docs/perf/archive/<date>-<step>/):
- sys_abi_bench_run*.txt: a system call through the PowerPC ABI against the reference runtime's;
- host_abi_bench_run*.txt: a title's call paths (a translated import call, a system call override) against the
  reference's path for the same call;
- sys_step12_bench_run*.txt: a system call against what the host offers for the same work;
- sys_kernel_bench_run*.txt (and any *_run*.txt with a bounds table): a call through the ABI and without it, against
  the original, with its lower bound on this host, the share of it reached and the verdict (100x, limit, open);
- D3D_PERF.md: a D3D native against the title's own function;
- cpu_e2e_bench_run*.txt, cpu_e2e_bench_<title>_run*.txt: a title's functions translated by Any360 against the
  reference runtime's recompilation (the set's total a call of each function).
- xdk_crt_limit_bench*.txt: a C runtime native against the title's recompiled code, with its lower bound (the
  larger of the call floor and the bandwidth floor, or for the math the chain's operation latencies);
- LIMITS.md: a function's lower bound (the 100x-or-limit rule, docs/perf/README.md): a table with the columns
  Function, Measure (as the function's row names it), Any360 (ns) (measured by the proof's own bench), Bound (ns) and
  Basis (which of the bandwidth, dependency chain, uops or call floor sets it). The latest folder wins, as for times.
For each function (and measure: input size, path), the latest folder that measured it wins; within a folder the fastest
of its runs is kept. Writes docs/perf/FUNCTIONS.md and docs/perf/functions.json.

  python -I tools/perf_index.py
"""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ARCHIVE = ROOT / 'docs' / 'perf' / 'archive'
NUMBER = r'([0-9.]+)'
ABI_ROW = re.compile(rf'^  (.+?)\s+\|\s+{NUMBER}\s+\|\s+{NUMBER}\s+{NUMBER}\s+{NUMBER}\s+\|\s+{NUMBER}x\s*$')
HOST_ROW = re.compile(rf'^  (.+?)\s+([0-9]+) \|\s+{NUMBER}\s+{NUMBER}\s+{NUMBER}\s+\|'
                      rf'(?:\s+{NUMBER}\s+{NUMBER}\s+{NUMBER}\s+\|\s+{NUMBER}x|\s+-\s+-\s+-\s+\|)\s*$')


def number(text):
    return float(text) if text not in (None, '') else None


def abi_rows(path):
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = ABI_ROW.match(line)
        if m and not m.group(1).startswith('('):
            name, original, ns, size, allocs, _ = m.groups()
            yield (name.strip(), 'through the ABI'), {'ns': float(ns), 'bytes': float(size), 'allocs': float(allocs),
                                                      'versus': 'original', 'versus_ns': float(original)}


BOUND_ROW = re.compile(rf'^  (.+?)\s+\|\s+(abi|direct)\s+\|\s+{NUMBER}\s+\|\s+{NUMBER}\s+\|\s+{NUMBER}\s+\|\s+'
                       rf'{NUMBER}\s+\|\s+{NUMBER}%\s+\|\s+{NUMBER}x\s+\|\s+{NUMBER}x\s+\|\s+(\S+)\s*$')


def bound_rows(path):
    rows = dict(abi_rows(path))
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = BOUND_ROW.match(line)
        if not m:
            continue
        name, side, measured, _, _, bound, share, _, speed, verdict = m.groups()
        name = name.strip()
        bound_fields = {'bound_ns': float(bound), 'share': float(share), 'verdict': verdict}
        if side == 'abi' and (name, 'through the ABI') in rows:
            rows[(name, 'through the ABI')].update(bound_fields)
        elif side == 'direct':
            original = float(speed) * float(measured)
            abi = rows.get((name, 'through the ABI'))
            rows[(name, 'without the ABI')] = dict(
                {'ns': float(measured), 'bytes': abi['bytes'] if abi else 0.0, 'allocs': abi['allocs'] if abi else 0.0,
                 'versus': 'original', 'versus_ns': abi['versus_ns'] if abi else original}, **bound_fields)
    yield from rows.items()


def host_rows(path):
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = HOST_ROW.match(line)
        if m:
            name, size, ns, b, allocs, host_ns, _, _, _ = m.groups()
            yield (name.strip(), f'{size} bytes, without the ABI'), {
                'ns': float(ns), 'bytes': float(b), 'allocs': float(allocs), 'versus': 'host' if host_ns else None,
                'versus_ns': number(host_ns)}


def d3d_rows(path):
    columns = None
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        if not line.startswith('|'):
            columns = None
            continue
        cells = [c.strip() for c in line.strip('|').split('|')]
        if cells and cells[0] == 'Case':
            columns = cells
            continue
        if columns is None or set(cells[0]) <= set('-: '):
            continue
        row = dict(zip(columns, cells))
        try:
            ns = float(row['Any360 (ns)'])
            title_ns = float(row['Title (ns)'])
        except (KeyError, ValueError):
            continue
        allocated = re.match(r'([0-9.]+) B / ([0-9.]+)', row.get('Any360 allocated', ''))
        yield (row['Case'], 'D3D native against the title'), {
            'ns': ns, 'bytes': float(allocated.group(1)) if allocated else None,
            'allocs': float(allocated.group(2)) if allocated else None, 'versus': 'title', 'versus_ns': title_ns}


CPU_TOTAL = re.compile(rf'^cpu_e2e_bench: total a call of each function: Any360 {NUMBER} ns, ReXGlue {NUMBER} ns')
CPU_SET = re.compile(r'^cpu_e2e_bench: (\w+), (\d+) functions(?: \((\d+) instructions\))?')
CPU_ALLOCATED = re.compile(rf'^cpu_e2e_bench: allocated per call {NUMBER} B in {NUMBER} allocations')


def cpu_rows(path):
    text = path.read_text(encoding='utf-8', errors='replace').splitlines()
    found = {}
    for line in text:
        for key, pattern in (('set', CPU_SET), ('total', CPU_TOTAL), ('allocated', CPU_ALLOCATED)):
            m = pattern.match(line)
            if m:
                found[key] = m.groups()
    if len(found) == 3:
        title, count, instructions = found['set']
        size = f'{count} functions ({int(instructions):,} instructions)' if instructions else f'{count} functions'
        yield (f'CPU translation ({title})', f'{size}, total a call of each'), {
            'ns': float(found['total'][0]), 'bytes': float(found['allocated'][0]),
            'allocs': float(found['allocated'][1]), 'versus': 'reference recompilation',
            'versus_ns': float(found['total'][1])}


GLUE_ROW = re.compile(rf'^  (.+?)\s+\|\s+{NUMBER}\s+\|\s+{NUMBER}\s+\|\s+{NUMBER}\s+{NUMBER}')
# host_abi_bench's paths a title's call takes, each against the reference's path for the same call.
GLUE_PAIRS = [('KeQueryPerformanceFrequency import call', 'bl from translated code',
               'bl import, Any360 translated: lr, CallImport', 'bl import, recompiled: lr, thunk, runtime\'s export',
               'recompiled import call'),
              ('KeGetCurrentProcessType system call', 'title override, group on',
               '__imp__KeGetCurrentProcessType, override, group on', 'ReXGlue __imp__KeGetCurrentProcessType',
               'reference export')]


def glue_rows(path):
    found = {}
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = GLUE_ROW.match(line)
        if m:
            found[m.group(1).strip()] = (float(m.group(2)), float(m.group(4)), float(m.group(5)))
    for name, measure, ours, theirs, versus in GLUE_PAIRS:
        if ours in found and theirs in found:
            ns, size, allocs = found[ours]
            yield (name, measure), {'ns': ns, 'bytes': size, 'allocs': allocs, 'versus': versus,
                                    'versus_ns': found[theirs][0]}


CRT_HEAD = re.compile(r'^(\S.*?) \((bytes|elements|call)\), ns a call:')
CRT_ROW = re.compile(rf'^\s+(\d+) \|\s+{NUMBER} ->\s+{NUMBER} \(\s*{NUMBER}x\) \|\s+{NUMBER} \|\s+{NUMBER} \|\s+{NUMBER} \|')
CRT_MATH = re.compile(rf'^  (\S+)\s+(.+?)\s+\|\s+{NUMBER} ->\s+{NUMBER} \(\s*{NUMBER}x\) \|\s+{NUMBER} \|\s+{NUMBER} \|\s+{NUMBER} \|')
CRT_ALLOCATED = re.compile(rf'^xdk_crt_limit_bench: allocated per call {NUMBER} B in {NUMBER} allocations')


def crt_limit_rows(path):
    lines = path.read_text(encoding='utf-8', errors='replace').splitlines()
    allocated = next((CRT_ALLOCATED.match(l).groups() for l in lines if CRT_ALLOCATED.match(l)), ('0', '0'))
    name = unit = None
    for line in lines:
        head = CRT_HEAD.match(line)
        if head:
            name, unit = head.groups()
            continue
        common = {'bytes': float(allocated[0]), 'allocs': float(allocated[1]), 'versus': 'title'}
        m = CRT_ROW.match(line)
        if m and name:
            size, ref, nat, _, call, bandwidth, bound = m.groups()
            measure = 'a call' if unit == 'call' else f'{size} {unit}'
            yield (name, f'{measure}, against the recompiled code'), dict(
                common, ns=float(nat), versus_ns=float(ref), limit={
                    'bound_ns': float(bound), 'bound_measured_ns': float(nat),
                    'bound_basis': 'bandwidth' if float(bandwidth) > float(call) else 'call floor'})
            continue
        m = CRT_MATH.match(line)
        if m:
            function, way, ref, nat, _, _, _, bound = m.groups()
            yield (function, f'{way}, a chain of calls'), dict(
                common, ns=float(nat), versus_ns=float(ref), limit={
                    'bound_ns': float(bound), 'bound_measured_ns': float(nat), 'bound_basis': 'dependency chain'})


SOURCES = [('host_abi_bench_run*.txt', glue_rows), ('sys_abi_bench_run*.txt', abi_rows), ('xam_abi_bench_run*.txt', abi_rows), ('sys_step12_bench_run*.txt', host_rows), ('D3D_PERF.md', d3d_rows),
           ('cpu_e2e_bench_run*.txt', cpu_rows), ('cpu_e2e_bench_*_run*.txt', cpu_rows),
           ('xdk_crt_limit_bench*.txt', crt_limit_rows),
           ('sys_kernel_bench_run*.txt', bound_rows)]


def limit_rows(path):
    columns = None
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        if not line.startswith('|'):
            columns = None
            continue
        cells = [c.strip() for c in line.strip('|').split('|')]
        if cells and cells[0] == 'Function':
            columns = cells
            continue
        if columns is None or set(cells[0]) <= set('-: '):
            continue
        row = dict(zip(columns, cells))
        try:
            yield (row['Function'], row['Measure']), {'bound_ns': float(row['Bound (ns)']),
                                                      'bound_measured_ns': float(row['Any360 (ns)']),
                                                      'bound_basis': row.get('Basis', '')}
        except (KeyError, ValueError):
            continue


def collect_limits():
    limits = {}
    for folder in sorted(p for p in ARCHIVE.iterdir() if p.is_dir()):
        path = folder / 'LIMITS.md'
        if path.exists():
            for key, row in limit_rows(path):
                limits[key] = dict(row, bound_archive=folder.name)
    return limits


def limit_status(speed, ceiling, of_bound):
    if speed is not None and speed >= 100:
        return '100x'
    if ceiling is None:
        return ''
    if ceiling < 100:
        return 'limit < 100x'
    return 'at limit' if of_bound is not None and of_bound >= 80 else 'open'


def collect():
    latest, first = {}, {}
    for folder in sorted(p for p in ARCHIVE.iterdir() if p.is_dir()):
        found = {}
        for pattern, reader in SOURCES:
            for path in sorted(folder.glob(pattern)):
                for key, row in reader(path):
                    if key not in found or row['ns'] < found[key]['ns']:
                        found[key] = row
        for key, row in found.items():
            latest[key] = dict(row, archive=folder.name)
            first.setdefault(key, folder.name)
    return latest, first


def main():
    latest, first = collect()
    limits = collect_limits()
    for key in sorted(set(limits) - set(latest)):
        print(f'perf index: LIMITS.md row without a measure: {key[0]} ({key[1]}), {limits[key]["bound_archive"]}')
    rows = []
    for (name, measure), r in sorted(latest.items(), key=lambda kv: (kv[0][0].lower(), kv[0][1])):
        speed = r['versus_ns'] / r['ns'] if r.get('versus_ns') and r['ns'] else None
        row = {'function': name, 'measure': measure, 'ns': r['ns'], 'bytes': r['bytes'], 'allocs': r['allocs'],
               'versus': r['versus'], 'versus_ns': r['versus_ns'], 'speed': speed, 'archive': r['archive'],
               'first': first[(name, measure)]}
        limit = limits.get((name, measure)) or (dict(r['limit'], bound_archive=r['archive']) if r.get('limit') else None)
        ceiling = of_bound = None
        if limit:
            ceiling = r['versus_ns'] / limit['bound_ns'] if r.get('versus_ns') and limit['bound_ns'] else None
            of_bound = 100 * limit['bound_ns'] / limit['bound_measured_ns'] if limit['bound_measured_ns'] else None
            row.update(limit, ceiling=ceiling, of_bound=of_bound)
        row['limit'] = limit_status(speed, ceiling, of_bound)
        rows.append(row)
    out = ROOT / 'docs' / 'perf'
    (out / 'functions.json').write_text(json.dumps(rows, indent=0, separators=(',', ':')) + '\n', encoding='utf-8')

    def fmt(v, digits=1):
        return '' if v is None else f'{v:.{digits}f}'

    md = ['# Measured functions', '',
          'Generated by `tools/perf_index.py` from the bench outputs in [archive/](archive/): each function with its '
          'latest measure (the fastest run of the latest folder that measured it). `versus` is what it was compared '
          'with: the original through the PowerPC ABI, the host doing the same work, or the title\'s own function. '
          'Speed = versus / Any360 (> 1: Any360 faster). `first` is the folder that measured it first: where it was '
          'ported or last changed in its own step, with its NOTES.md.', '',
          'Bound: the lower bound of the function\'s latest LIMITS.md (bound ns, from the bandwidth, the dependency '
          'chain, the uops or the call floor); ceiling = versus ns / bound ns, the most speed any rewrite could reach; '
          '% of bound = bound ns / the proof\'s own measured ns. Limit: 100x (speed >= 100), limit < 100x (ceiling '
          'under 100: the rule is met by the proof), at limit (>= 80% of the bound), open.', '',
          f'{len({r["function"] for r in rows})} functions, {len(rows)} measures; '
          + ', '.join(f'{sum(r["limit"] == k for r in rows)} {k}' for k in ('100x', 'limit < 100x', 'at limit', 'open'))
          + f', {sum(not r["limit"] for r in rows)} without a bound.', '',
          '| function | measure | ns | B a call | allocs a call | versus | versus ns | speed | bound ns | ceiling | '
          '% of bound | limit | latest | first |',
          '|---|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---|---|---|']
    for r in rows:
        md.append(f'| {r["function"]} | {r["measure"]} | {fmt(r["ns"])} | {fmt(r["bytes"])} | {fmt(r["allocs"], 2)} | '
                  f'{r["versus"] or ""} | {fmt(r["versus_ns"])} | {fmt(r["speed"], 2) + "x" if r["speed"] else ""} | '
                  f'{fmt(r.get("bound_ns"), 2)} | {fmt(r.get("ceiling"), 1) + "x" if r.get("ceiling") else ""} | '
                  f'{fmt(r.get("of_bound"), 0)} | {r["limit"]} | '
                  f'[{r["archive"]}](archive/{r["archive"]}/) | [{r["first"]}](archive/{r["first"]}/) |')
    (out / 'FUNCTIONS.md').write_text('\n'.join(md) + '\n', encoding='utf-8')
    print(f'perf index: {len({r["function"] for r in rows})} functions, {len(rows)} measures')


if __name__ == '__main__':
    main()
