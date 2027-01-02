#!/usr/bin/env python3
"""Index of every function measured in docs/perf/archive, by name: its latest time, bytes and allocations a call.

Reads the bench outputs kept in the archive folders (docs/perf/archive/<date>-<step>/):
- sys_abi_bench_run*.txt: a system call through the PowerPC ABI against the reference runtime's;
- host_crypt_bench_run*.txt: the XeCrypt digests at each size, against the reference's export where it computes the
  digest, else the host's library (CNG); the row's versus says which.
- host_abi_bench_run*.txt: a title's call paths (a translated import call, a system call override) against the
  reference's path for the same call;
- sys_step12_bench_run*.txt: a system call against what the host offers for the same work;
- sys_kernel_bench_run*.txt (and any *_run*.txt with a bounds table): a call through the ABI and without it, against
  the original, with its lower bound on this host, the share of it reached and the verdict (100x, limit, open);
- D3D_PERF.md: a D3D native against the title's own function (the in-game self-test);
- host_d3d_limit_bench_run*.txt: the same measure on the host, a D3D state native through its binding against the
  title's recompiled function (the median of alternating runs), superseding the self-test's row of an older folder;
  a row whose Bound column says no is a native the binding does not run (status: not bound);
- cpu_e2e_bench_run*.txt, cpu_e2e_bench_<title>_run*.txt: a title's functions translated by Any360 against the
  reference runtime's recompilation (the set's total a call of each function);
- xdk_crt_limit_bench*.txt: a C runtime native against the title's recompiled code, with its lower bound (the
  larger of the call floor and the bandwidth floor, or for the math the chain's operation latencies);
  xdk_xaudio_mix_bench_run*.txt: XAudio's mix the same way (its shapes by entries or channels);
- cpu_dispatch_bench_*run*.txt: an indirect call (bctr / bctrl) through Any360's 4-byte table against the 8-byte one,
  table in cache and out of it (cold pairs).
- cpu_reservation_bench_run*.txt: a reservation section without the global lock against the recompilation's, under it,
  and mftb's clock read (the same on both sides);
- sys_affinity_bench_run*.txt: KeSetAffinityThread on the calling thread (sys_object_tests' timing line);
- LIMITS.md: a function's lower bound (the 100x-or-limit rule, docs/perf/README.md): a table with the columns
  Function, Measure (as the function's row names it), Any360 (ns) (measured by the proof's own bench), Bound (ns) and
  Basis (which of the bandwidth, dependency chain, uops or call floor sets it). The latest folder wins, as for times.
- cpu_scalar_bench_run*.txt: one translated PowerPC instruction in a block of 64, ns an instruction, against the
  reference runtime's statements for it.
- host_guest_fibers*.txt: XAPI's SwitchToFiber on Any360's guest fibers (host_guest_fibers_tests' benchmark), ns and
  host memory a switch; the title's own code has no time (recompiled, it does not switch).
- host_xapi_fiber_create_run*.txt: XAPI's CreateFiber and ConvertThreadToFiber against each title's recompiled
  function through the ABI (host_xapi_fiber_create_tests --bench).
- host_d3d_texture_run*.txt: D3DDevice_CreateTexture against each title module's recompiled function through the ABI
  (host_d3d_texture_tests --bench); xdk_d3d_binder_variants_run*.txt: the D3D binders on Crackdown's and Mirror's
  Edge's layouts against their recompiled functions (xdk_d3d_binder_variants_tests --bench).
- xdk_xaudio_i3dl2_bench_run*.txt: XAudio's I3DL2 reverb against the title's recompiled code, in the C runtime
  benches' form (a call, its floors: dependency chain and operations at throughput).
- xdk_xmem_stream_run*.txt: XMemDecompressStream a stream against the title's recompiled code through the ABI
  (xdk_xmem_stream_builds_tests_<title> <image> bench).
- xdk_xmem_whole_run*.txt, xdk_xapi_bench_run*.txt: the one-shot XMemDecompress (xdk_xmem_whole_builds_tests_<title>
  <image> bench), MultiByteToWideChar and XAPI's functions over one kernel call (xdk_xapi_text_bench,
  xdk_xapi_kernel_bench), each against the title's own function.
- xdk_zlib_123_bench_forza2_*_run*.txt: zlib 1.2.3's inflate_fast against Forza 2's recompiled code by the call's
  symbols, with its lower bound (xdk_zlib_123_builds_tests_<title> bench; the other titles' files are the notes').
- *bench.txt: the lines "<test>: <function>[, <case>]: <n> ns a call, <n> allocations and <n> bytes a call" the input and
  glyph tests print with --bench: no original to compare with.
- times/flush-*.txt: the shader flush against each title's recompiled code (host_d3d_flush_shaders_tests <title> bench),
  one row a kind of call, the medians of its states.
- lionhead_huffman_bench_run*.txt: the Lionhead engine's Huffman block image decoders against the title's recompiled
  code through the ABI (lionhead_huffman_image_builds_tests_<title> bench), one row an image size.
- lionhead_noise_shaping_bench_run*.txt: the Lionhead engine's dither and noise-shaping block against the title's
  recompiled code through the ABI (lionhead_noise_shaping_builds_tests_<title> bench), one row a channel count and
  filter order.
For each function (and measure: input size, path), the latest folder that measured it wins; within a folder the fastest
of its runs is kept. Writes docs/perf/FUNCTIONS.md and docs/perf/functions.json.

  python -I tools/perf_index.py
"""
import json
import re
import statistics
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ARCHIVE = ROOT / 'docs' / 'perf' / 'archive'
NUMBER = r'([0-9.]+)'
# A row with `-` for the original has no original: no speed column, or `-` in it.
ABI_ROW = re.compile(rf'^  (.+?)\s+\|\s+(?:{NUMBER}|(-))\s+\|\s+{NUMBER}\s+{NUMBER}\s+{NUMBER}\s+\|'
                     rf'(?(2)\s+{NUMBER}x|(?:\s+-)?)\s*$')
HOST_ROW = re.compile(rf'^  (.+?)\s+([0-9]+) \|\s+{NUMBER}\s+{NUMBER}\s+{NUMBER}\s+\|'
                      rf'(?:\s+{NUMBER}\s+{NUMBER}\s+{NUMBER}\s+\|\s+{NUMBER}x|\s+-\s+-\s+-\s+\|)\s*$')


def number(text):
    return float(text) if text not in (None, '') else None


def abi_rows(path):
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = ABI_ROW.match(line)
        if m and not m.group(1).startswith('(') and '->' not in m.group(1):
            name, original, _, ns, size, allocs, _ = m.groups()
            yield (name.strip(), 'through the ABI'), {'ns': float(ns), 'bytes': float(size), 'allocs': float(allocs),
                                                      'versus': 'original' if original else None,
                                                      'versus_ns': number(original)}


def title_rows(path):
    """abi_rows of a title's own function: a system call of the same name stubbed by the reference is not it."""
    for key, row in abi_rows(path):
        yield key, dict(row, title_code=True)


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
            'allocs': float(allocated.group(2)) if allocated else None,
            'versus': 'title, not bound' if row.get('Bound', 'yes').startswith('no') else 'title', 'versus_ns': title_ns}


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


CRT_HEAD = re.compile(r"^(\S.*?) \((bytes|elements|call|digits|entries|channels)\), ns a call:")
CRT_ROW = re.compile(rf'^\s+(\d+) \|\s+{NUMBER} ->\s+{NUMBER} \(\s*{NUMBER}x\) \|\s+{NUMBER} \|\s+{NUMBER} \|\s+{NUMBER} \|')
CRT_MATH = re.compile(rf'^  (\S+)\s+(.+?)\s+\|\s+{NUMBER} ->\s+{NUMBER} \(\s*{NUMBER}x\) \|\s+{NUMBER} \|\s+{NUMBER} \|\s+{NUMBER} \|')
CRT_ALLOCATED = re.compile(rf'^xdk_\w+_bench: allocated per call {NUMBER} B in {NUMBER} allocations')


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


BUILD_HEAD = re.compile(r"^(XAudio .+?) \((\w+)\), ns a call:")
BUILD_ROW = re.compile(rf'^\s+\d+ \|\s+{NUMBER} ->\s+{NUMBER} \(\s*{NUMBER}x\) \|')
BUILD_ALLOCATED = re.compile(rf'^XAudio .+?: allocated per call {NUMBER} B in {NUMBER} allocations')


def build_rows(path):
    """xdk_xaudio_*_builds_tests_<title> bench: one row a native and title build, the median over the runs."""
    lines = path.read_text(encoding='utf-8', errors='replace').splitlines()
    allocated = next((BUILD_ALLOCATED.match(l).groups() for l in lines if BUILD_ALLOCATED.match(l)), ('0', '0'))
    name = None
    for line in lines:
        head = BUILD_HEAD.match(line)
        if head:
            name = head.groups()
            continue
        m = BUILD_ROW.match(line)
        if m and name:
            ref, nat, _ = m.groups()
            yield (name[0], f'{name[1]} build, against the recompiled code'), {
                'ns': float(nat), 'bytes': float(allocated[0]), 'allocs': float(allocated[1]), 'versus': 'title',
                'versus_ns': float(ref)}
            name = None


ZLIB_HEAD = re.compile(r'^(zlib 1\.2\.3 .+?) \(symbols\), ns a call:')
ZLIB_ROW = re.compile(rf'^\s+(\d+) \|\s+{NUMBER} ->\s+{NUMBER} \(\s*{NUMBER}x\) \|\s+{NUMBER} \|')


def zlib_rows(path):
    """xdk_zlib_123_builds_tests_<title>_<address> bench: a call by its symbols, and its chain of lookups (the bound)."""
    lines = path.read_text(encoding='utf-8', errors='replace').splitlines()
    allocated = next((CRT_ALLOCATED.match(l).groups() for l in lines if CRT_ALLOCATED.match(l)), ('0', '0'))
    name = None
    for line in lines:
        head = ZLIB_HEAD.match(line)
        if head:
            name = head.group(1)
            continue
        m = ZLIB_ROW.match(line)
        if m and name:
            size, ref, nat, _, chain = m.groups()
            yield (name, f'{size} symbols, against the recompiled code'), {
                'ns': float(nat), 'bytes': float(allocated[0]), 'allocs': float(allocated[1]), 'versus': 'title',
                'versus_ns': float(ref), 'limit': {'bound_ns': float(chain), 'bound_measured_ns': float(nat),
                                                   'bound_basis': 'dependency chain'}}


CRYPT_ROW = re.compile(rf'^  (.+?)\s+\|\s+([0-9]+) B \|\s+{NUMBER} \|\s+{NUMBER}\s+{NUMBER} \|\s+(\S+)\s+{NUMBER} \|\s+host\s+{NUMBER}')


def crypt_rows(path):
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = CRYPT_ROW.match(line)
        if m:
            name, size, ns, size_bytes, allocs, versus, versus_ns, _ = m.groups()
            yield (name.strip(), f'{size} bytes, without the ABI'), {
                'ns': float(ns), 'bytes': float(size_bytes), 'allocs': float(allocs), 'versus': None if versus == '-' else versus,
                'versus_ns': number(versus_ns) or None}


DISPATCH_TITLE = re.compile(r'^cpu_dispatch_bench: (\w+) layout')
DISPATCH_CASE = re.compile(r'^cpu_dispatch_bench: (\d+) distinct targets?, (.+)$')
DISPATCH_ROW = re.compile(rf'^cpu_dispatch_bench:\s+(.+?)\s+{NUMBER} ns\s+{NUMBER} cycles\s+{NUMBER} allocations\s+{NUMBER} bytes')
DISPATCH_PAIR = re.compile(rf'^cpu_dispatch_bench:\s+8-byte table\s+{NUMBER} ns\s+{NUMBER} cycles \| 4-byte table\s+{NUMBER} ns\s+'
                           rf'{NUMBER} cycles \| {NUMBER} allocations\s+{NUMBER} bytes')


def dispatch_rows(path):
    """cpu_dispatch_bench: an indirect call through the 4-byte table against the 8-byte one, table in cache (rows) or
    out of it (cold pairs)."""
    title, case, entries, rows = None, None, False, {}
    for line in path.read_text(encoding='utf-8-sig', errors='replace').splitlines():
        if m := DISPATCH_TITLE.match(line):
            title = m.group(1)
        elif line.startswith('cpu_dispatch_bench: targets = the title'):
            entries = True
        elif m := DISPATCH_CASE.match(line):
            case = (m.group(1), 'vtable' if 'vtable' in m.group(2) else 'register')
            rows = {}
        elif case and (m := DISPATCH_PAIR.match(line)):
            targets = "the title's entries" if entries else 'uniform'
            yield ('Indirect call dispatch (bctr / bctrl)',
                   f'{title}, {case[0]} targets ({targets}), {case[1]}, table from DRAM'), {
                'ns': float(m.group(3)), 'bytes': float(m.group(6)), 'allocs': float(m.group(5)),
                'versus': '8-byte table', 'versus_ns': float(m.group(1))}
        elif case and (m := DISPATCH_ROW.match(line)):
            rows[m.group(1)] = (float(m.group(2)), float(m.group(4)), float(m.group(5)))
            wide = rows.get("recompiled dispatch (= Any360's binding)")
            narrow = rows.get('compact table: 4-byte offset, same checks')
            if wide and narrow and m.group(1).startswith('compact'):
                yield ('Indirect call dispatch (bctr / bctrl)', f'{title}, {case[0]} targets, {case[1]}, table in cache'), {
                    'ns': narrow[0], 'bytes': narrow[2], 'allocs': narrow[1], 'versus': '8-byte table',
                    'versus_ns': wide[0]}


RESERVATION_ROW = re.compile(rf'^  (.+?\))\s+([0-9]+)\s+(no|yes) \|\s+{NUMBER}\s+{NUMBER}\s+{NUMBER} \|.*\|\s+'
                             rf'{NUMBER} / {NUMBER}\s*$')
AFFINITY = re.compile(rf'KeSetAffinityThread on itself.*?moving {NUMBER} / {NUMBER} / {NUMBER}, staying {NUMBER} / '
                      rf'{NUMBER} / {NUMBER}; on a simulated 2-processor host with the system\'s hint, moving {NUMBER} / '
                      rf'{NUMBER} / {NUMBER}, staying {NUMBER} / {NUMBER} / {NUMBER}; on a simulated 6-processor host '
                      rf'\(no hint\), moving {NUMBER} / {NUMBER} / {NUMBER}; .*?pinned\): {NUMBER} ns')


TIME_BASE = re.compile(rf'time base: the host\'s clock read {NUMBER} ns, the time stamp counter alone {NUMBER} ns')


def reservation_rows(path):
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = RESERVATION_ROW.match(line)
        if m and m.group(3) == 'no':
            name, threads, _, original, any360, _, bytes_, allocs = m.groups()
            yield (f'Reservation section, {name}', f'{threads} thread(s), without the global lock'), {
                'ns': float(any360), 'bytes': float(bytes_), 'allocs': float(allocs),
                'versus': 'reference recompilation (global lock)', 'versus_ns': float(original)}
    m = TIME_BASE.search(path.read_text(encoding='utf-8', errors='replace'))
    if m:
        clock = float(m.group(1))
        yield ('mftb (time base)', 'one read, the host\'s clock under both'), {
            'ns': clock, 'bytes': 0.0, 'allocs': 0.0, 'versus': 'the console runtime (the same clock)',
            'versus_ns': clock}


# The ReXGlue column is `-` for a word no title has; a lowest of nothing measured can read below zero.
INSTRUCTION_ROW = re.compile(rf'^ {{2}}([a-z][a-z0-9_.]*) \(one\) +\| +(?:{NUMBER} \(-?[\d.]+\)|-) \| +{NUMBER} \(-?[\d.]+\) \|'
                             rf'[^|]*\|[^|]*\| +(\d+) / (\d+)', re.M)


def instruction_rows(path):
    for m in INSTRUCTION_ROW.finditer(path.read_text(encoding='utf-8-sig', errors='replace')):
        name, original, ns, size, allocs = m.groups()
        yield (f'{name} (translated instruction)', 'ns an instruction, registers in the context'), {
            'ns': float(ns), 'bytes': float(size), 'allocs': float(allocs),
            'versus': 'reference recompilation' if original else None,
            'versus_ns': float(original) if original else None}


def affinity_rows(path):
    m = AFFINITY.search(path.read_text(encoding='utf-8', errors='replace'))
    if not m:
        return
    v = [float(x) for x in m.groups()]
    console = v[15]
    for measure, (ns, bytes_, allocs), versus in (
            ('on itself, 6 or more processors, moving', v[12:15], console),
            ('on itself, staying on its hardware thread', v[3:6], console),
            ('on itself, fewer than 6 processors, moving (the system\'s hint)', v[6:9], None)):
        yield ('KeSetAffinityThread', measure), {
            'ns': ns, 'bytes': bytes_, 'allocs': allocs,
            'versus': 'the console runtime\'s work (the host thread pinned)' if versus else 'the console runtime '
                      '(a warning logged each call)', 'versus_ns': versus}


SCALAR_ROW = re.compile(rf'^  (\w+) \((chain|independent)(?:, kept)?\)\s+\|\s+{NUMBER}\s+\|\s+{NUMBER}\s+{NUMBER}'
                        rf'\s+{NUMBER}\s+\|')


def scalar_rows(path):
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        m = SCALAR_ROW.match(line)
        if m:
            name, form, original, ns, size, allocs = m.groups()
            yield (f'{name} (translated instruction)', f'ns an instruction, {form}'), {
                'ns': float(ns), 'bytes': float(size), 'allocs': float(allocs),
                'versus': 'reference recompilation', 'versus_ns': float(original)}


FIBER_TIME = re.compile(rf'^Any360 XapiSwitchToFiber \(stack pointer call stubbed\):\s+{NUMBER} ns a switch')
FIBER_ALLOC = re.compile(rf'^host allocations: {NUMBER} a switch, {NUMBER} B a switch')


def fiber_rows(path):
    ns = None
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        line = line.lstrip('\ufeff')
        m = FIBER_TIME.match(line)
        if m:
            ns = float(m.group(1))
            continue
        m = FIBER_ALLOC.match(line)
        if m and ns is not None:
            yield ('XapiSwitchToFiber', 'a switch, stack pointer call stubbed'), {
                'ns': ns, 'bytes': float(m.group(2)), 'allocs': float(m.group(1)), 'versus': None, 'versus_ns': None}
            ns = None


CALL_LINE = re.compile(rf'^(\w+): (.+): {NUMBER} ns a (call|sample), {NUMBER} allocations and {NUMBER} bytes a \4\b')
# The benches' labels that do not name the function by themselves.
CALL_NAMES = {('sys_input_tests', 'Map'): ('InputMapper::Map', None),
              ('host_prompts_tests', 'the function alone'): ('A title\'s prompt function', 'the test\'s own, called alone'),
              ('host_prompts_tests', 'bound'): ('A title\'s prompt function', 'bound to Any360\'s glyphs')}


def call_rows(path):
    for line in path.read_text(encoding='utf-8-sig', errors='replace').splitlines():
        m = CALL_LINE.match(line)
        if not m:
            continue
        name, case = re.fullmatch(r'((?:\([^)]*\)|,(?! )|[^,])*)(?:, (.*))?', m.group(2)).groups()
        name, measure = CALL_NAMES.get((m.group(1), name), (name, None))
        yield (name, measure or case or f'a {m.group(4)}'), {
            'ns': float(m.group(3)), 'bytes': float(m.group(6)), 'allocs': float(m.group(5)), 'versus': None,
            'versus_ns': None}


# host_d3d_own_draw_tests --bench: a case's two sides, then its least work, which names the title's address.
OWN_DRAW_LINE = re.compile(rf'^\s+\S+\s+(\w+)\s+(clean|dirty)\s+\|\s*original\s+\S+\s+{NUMBER}.*\|\s*Any360\s+\S+\s+{NUMBER}')
OWN_DRAW_LEAST = re.compile(r'^\s+LEAST\|(\w+)\|([0-9A-F]{8})\|')


def own_draw_rows(path):
    case = None
    for line in path.read_text(encoding='utf-8-sig', errors='replace').splitlines():
        m = OWN_DRAW_LINE.match(line)
        if m:
            case = m.groups()
            continue
        m = OWN_DRAW_LEAST.match(line)
        if m and case:
            function, state, title_ns, ns = case
            yield (f'D3DDevice_{function} ({m.group(1)} {m.group(2)})', state), {
                'ns': float(ns), 'bytes': None, 'allocs': None, 'versus': "the title's code", 'versus_ns': float(title_ns)}
            case = None


# host_d3d_flush_shaders_tests <title> bench: a kind of call's states, each with the title's time and the native's.
FLUSH_LEAST = re.compile(rf'^\s+LEAST\|(\w+)\|([0-9A-F]{{8}})\|([^|]+)\|\d+\|.*\|title {NUMBER} ns,[^|]*\|native {NUMBER} ns')


def flush_rows(path):
    kinds = {}
    for line in path.read_text(encoding='utf-8-sig', errors='replace').splitlines():
        m = FLUSH_LEAST.match(line)
        if m:
            title, address, kind, title_ns, ns = m.groups()
            kinds.setdefault((f'D3D_FlushShaders ({title} {address})', kind), []).append((float(title_ns), float(ns)))
    for key, states in kinds.items():
        yield key, {'ns': statistics.median(ns for _, ns in states), 'bytes': None, 'allocs': None,
                    'versus': "the title's code", 'versus_ns': statistics.median(title for title, _ in states)}


SOURCES = [('host_crypt_bench_run*.txt', crypt_rows), ('host_abi_bench_run*.txt', glue_rows), ('cpu_dispatch_bench_*run*.txt', dispatch_rows), ('sys_abi_bench_run*.txt', abi_rows), ('xam_abi_bench_run*.txt', abi_rows), ('sys_memory_bench_run*.txt', abi_rows), ('sys_step12_bench_run*.txt', host_rows), ('D3D_PERF.md', d3d_rows), ('host_d3d_limit_bench_run*.txt', d3d_rows),
           ('cpu_e2e_bench_run*.txt', cpu_rows), ('cpu_e2e_bench_*_run*.txt', cpu_rows),
           ('xdk_crt_limit_bench*.txt', crt_limit_rows), ('xdk_xaudio_mix_bench_run*.txt', crt_limit_rows),
           ('sys_kernel_bench_run*.txt', bound_rows), ('cpu_reservation_bench_run*.txt', reservation_rows), ('cpu_instruction_bench_run*.txt', instruction_rows),
           ('sys_affinity_bench_run*.txt', affinity_rows), ('cpu_scalar_bench_run*.txt', scalar_rows),
           ('host_guest_fibers*.txt', fiber_rows), ('host_xapi_fiber_create_run*.txt', abi_rows),
           ('xdk_xaudio_i3dl2_bench_run*.txt', crt_limit_rows), ('bench_lane*_*-*.txt', build_rows),
           ('xdk_zlib_123_bench_forza2_*_run*.txt', zlib_rows),
           ('host_d3d_texture_run*.txt', abi_rows), ('xdk_d3d_binder_variants_run*.txt', abi_rows),
           ('xdk_xmem_stream_run*.txt', abi_rows),
           ('xdk_xmem_whole_run*.txt', title_rows), ('xdk_xapi_bench_run*.txt', title_rows),
           ('*bench.txt', call_rows), ('lionhead_huffman_bench_run*.txt', abi_rows),
           ('lionhead_noise_shaping_bench_run*.txt', abi_rows), ('draws-[0-9]*.txt', own_draw_rows),
           ('times/draws-[0-9]*.txt', own_draw_rows), ('times/flush-*.txt', flush_rows)]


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
                                                      'bound_basis': row.get('Basis', ''),
                                                      'differs': row.get('Differs', '')}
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


def reference_stubs():
    path = ROOT / 'docs' / 'perf' / 'reference_stubs.txt'
    return set(path.read_text(encoding='utf-8').split()) if path.exists() else set()


# A row is at its limit only when its measure is within this factor of its bound; further off, it is open.
LIMIT_FACTOR = 1.5
# A measure this many times faster than its bound shows the bound is no lower bound (the rest is the two benches' noise).
BEATEN_FACTOR = 1.1
BEATEN_STATUS = 'open (faster than its bound)'

# A bound that counts the console's own form is not a limit: its byte order, its registers and stack copied, its calling
# convention, a host instruction a PowerPC instruction. Removing them is Any360's work, so the function stays open.
CONSOLE_FORM = re.compile(r"big-endian|byte.?swap|\bABI\b|call floor|^floor \+|host pointer call|the field's own work|"
                          r"the handler's frame|guest state|register file|PPCContext|PowerPC|context loads?\b|back chain|lr store|callees alone|the override", re.I)
CONSOLE_FORM_STATUS = "open (its bound counts the console's form)"


def counts_console_form(name, basis):
    return name.endswith('(translated instruction)') or bool(CONSOLE_FORM.search(basis))


def limit_status(speed, ceiling, of_bound, versus=None, differs=''):
    if versus == 'stub':
        return 'stub'
    if versus and versus.endswith('not bound'):
        return 'not bound'
    if speed is not None and speed >= 100:
        return '100x'
    if differs:
        return f'differs: {differs}'
    if speed is not None and speed < 1:
        return f'open (slower than the {versus or "reference"})'
    if ceiling is None:
        if of_bound is None or speed is not None:
            return ''
        if of_bound > 100 * BEATEN_FACTOR:
            return BEATEN_STATUS
        return 'limit, no reference' if of_bound >= 100 / LIMIT_FACTOR else 'open'
    if of_bound is None or of_bound < 100 / LIMIT_FACTOR:
        return 'open'
    if of_bound > 100 * BEATEN_FACTOR:
        return BEATEN_STATUS
    return 'limit < 100x' if ceiling < 100 else 'at limit'


def retired_measures(path=None):
    """(function, measure) -> (the measure that replaces it, the version) from docs/perf/retired_measures.txt, one
    `function | measure | replaced by | version` a line."""
    path = path or ROOT / 'docs' / 'perf' / 'retired_measures.txt'
    retired = {}
    if path.exists():
        for line in path.read_text(encoding='utf-8-sig').splitlines():
            if not line.strip() or line.startswith('#'):
                continue
            cells = [c.strip() for c in line.split('|')]
            if len(cells) != 4 or not all(cells):
                raise SystemExit(f'perf index: retired_measures.txt: not `function | measure | replaced by | version`: {line}')
            retired[cells[0], cells[1]] = cells[2], cells[3]
    return retired


def retire(rows, retired):
    """Labels the listed rows "retired"; a listed row whose replacement has no measure of its own is an error."""
    measured = {(r['function'], r['measure']) for r in rows}
    for (name, measure), (replacement, version) in retired.items():
        if (name, replacement) not in measured or (name, replacement) in retired:
            raise SystemExit(f'perf index: {name} ({measure}) is retired for "{replacement}", which is not measured')
        if (name, measure) not in measured:
            print(f'perf index: retired row without a measure: {name} ({measure})')
    for r in rows:
        if (r['function'], r['measure']) in retired:
            r['limit'] = 'retired'
            r['replaced_by'], r['retired_in'] = retired[r['function'], r['measure']]


def counted(rows):
    return [r for r in rows if r['limit'] != 'retired']


def status_counts(rows):
    groups = {'100x': 0, 'limit < 100x': 0, 'at limit': 0, 'limit, no reference': 0, 'open': 0, 'differs': 0, 'stub': 0, 'not bound': 0, 'without a bound': 0}
    for r in counted(rows):
        status = r['limit']
        key = ('without a bound' if not status else 'open' if status.startswith('open')
               else 'differs' if status.startswith('differs') else status)
        groups[key] += 1
    return ', '.join(f'{n} {k}' for k, n in groups.items())


def index_row(name, measure, r, first, limits, stubs):
    if r['versus'] == 'original' and not r.get('title_code') and name.split(' ')[0] in stubs:
        r = dict(r, versus='stub')
    speed = None if r['versus'] == 'stub' else r['versus_ns'] / r['ns'] if r.get('versus_ns') and r['ns'] else None
    row = {'function': name, 'measure': measure, 'ns': r['ns'], 'bytes': r['bytes'], 'allocs': r['allocs'],
           'versus': r['versus'], 'versus_ns': r['versus_ns'], 'speed': speed, 'archive': r['archive'], 'first': first}
    limit = limits.get((name, measure)) or (dict(r['limit'], bound_archive=r['archive']) if r.get('limit') else None)
    ceiling = of_bound = None
    differs = ''
    if limit:
        refused = counts_console_form(name, limit['bound_basis'])
        ceiling = r['versus_ns'] / limit['bound_ns'] if speed and limit['bound_ns'] else None
        measured = r['ns']
        of_bound = 100 * limit['bound_ns'] / measured if measured else None
        differs = limit.get('differs', '')
        beaten = of_bound is not None and of_bound > 100 * BEATEN_FACTOR
        row.update(limit, ceiling=None if refused or beaten else ceiling, of_bound=of_bound)
    row['limit'] = limit_status(speed, ceiling, of_bound, r['versus'], differs)
    if row['limit'].startswith(('limit', 'at limit')) and refused:
        row['limit'] = CONSOLE_FORM_STATUS
    return row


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
    stubs = reference_stubs()
    rows = []
    for (name, measure), r in sorted(latest.items(), key=lambda kv: (kv[0][0].lower(), kv[0][1])):
        rows.append(index_row(name, measure, r, first[(name, measure)], limits, stubs))
    retire(rows, retired_measures())
    out = ROOT / 'docs' / 'perf'
    (out / 'functions.json').write_text(json.dumps(rows, indent=0, separators=(',', ':')) + '\n', encoding='utf-8')

    def fmt(v, digits=1):
        return '' if v is None else f'{v:.{digits}f}'

    md = ['# Measured functions', '',
          'Generated by `tools/perf_index.py` from the bench outputs in [archive/](archive/): each function with its '
          'latest measure (the fastest run of the latest folder that measured it). `versus` is what it was compared '
          'with: the original through the PowerPC ABI, the host doing the same work, or the title\'s own function; '
          '`stub` is an original that does no work (docs/perf/reference_stubs.txt), no speed and no ceiling. '
          'Speed = versus / Any360 (> 1: Any360 faster). `first` is the folder that measured it first: where it was '
          'ported or last changed in its own step, with its NOTES.md.', '',
          'Bound: the lower bound of the function\'s latest LIMITS.md (bound ns, from the bandwidth, the dependency '
          'chain or the uops); ceiling = versus ns / bound ns, the most speed any rewrite could reach; '
          '% of bound = bound ns / the latest measure. Limit: 100x (speed >= 100); stub (the original does no work, '
          'docs/perf/reference_stubs.txt: no speed, no ceiling); differs: <reason> (the LIMITS.md row\'s Differs '
          'column: the two sides do not do the same work); open (slower than ...) when slower than what it is compared '
          f'with; limit < 100x (ceiling under 100) or at limit (ceiling 100 or more) only with the measure within '
          f'{LIMIT_FACTOR}x of the bound; limit, no reference (a bound but nothing to compare with) within the same factor; '
          f'open otherwise. A bound that counts the console\'s form (its byte order, registers, stack, calling convention, '
          f'or a host instruction a PowerPC instruction) is not a limit, nor is one the measure beats by more than {BEATEN_FACTOR}x: no ceiling, and the function is open. retired: '
          f'listed in [retired_measures.txt](retired_measures.txt), replaced by another measure of the function, counted '
          f'nowhere.', '',
          f'{len({r["function"] for r in counted(rows)})} functions, {len(counted(rows))} measures; ' + status_counts(rows) + '.', '',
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
    print(f'perf index: {status_counts(rows)}')
    print(f'perf index: {len({r["function"] for r in counted(rows)})} functions, {len(counted(rows))} measures, '
          f'{len(rows) - len(counted(rows))} retired')


if __name__ == '__main__':
    main()
