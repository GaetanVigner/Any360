#!/usr/bin/env python3
"""tools/perf_index.py's limit labels on made-up rows: an original that is a stub, a row slower than its reference, a
LIMITS.md row that states how the two sides differ, a measure within and beyond the limit factor of its bound, 100x, a
row without a bound, a bound without a reference, retired rows, host_crypt_bench and host_d3d_limit_bench rows read back; and LIMITS.md's Differs column and the glyph benches' lines read back. Exits 1 on a failure.

  python -I tools/test_perf_index.py
"""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import perf_index  # noqa: E402

FAILURES = []


def check(condition, what):
    if not condition:
        FAILURES.append(what)
        print(f'FAIL: {what}')


def measure(ns, versus='original', versus_ns=100.0):
    return {'ns': ns, 'bytes': 0.0, 'allocs': 0.0, 'versus': versus, 'versus_ns': versus_ns, 'archive': 'a'}


def limit(bound, differs=''):
    return {'bound_ns': bound, 'bound_measured_ns': bound, 'bound_basis': '', 'differs': differs}


def console_form():
    def status(name, basis):
        limits = {(name, 'through the ABI'): dict(limit(9.0), bound_basis=basis)}
        return label(name, measure(10.0), limits)
    for name, basis in (('atoi', 'work floor 9 ns measured (the frame stored big-endian)'), ('KeX', 'ABI floor'),
                        ('strlen', 'call floor'), ('Field_X', "work floor: the field's own work through the same signature"),
                        ('Md5', '2 x 3 ns, each loading and storing the guest state'),
                        ('add (translated instruction)', 'the result is a source of the next copy: 1 cycle')):
        row = status(name, basis)
        check(row['limit'] == perf_index.CONSOLE_FORM_STATUS and row['ceiling'] is None, f'refused bound: {basis}: {row["limit"]}')
    for basis in ('bandwidth', 'dependency chain', '4 x 1.2 ns + 64 x (4 shaNrnds2) cycles', 'the bare QueryPerformanceCounter'):
        row = status('memcpy', basis)
        check(row['limit'] == 'limit < 100x' and row['ceiling'], f'kept bound: {basis}: {row["limit"]}')


def retirement():
    def rows():
        return [{'function': 'f', 'measure': 'through the ABI', 'limit': 'open'},
                {'function': 'f', 'measure': 'called directly', 'limit': '100x'}]
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'retired_measures.txt'
        path.write_text('# comment\n\nf | through the ABI | called directly | 0.1.2000\n', encoding='utf-8')
        retired = perf_index.retired_measures(path)
        got = rows()
        perf_index.retire(got, retired)
        check(got[0]['limit'] == 'retired' and got[0]['replaced_by'] == 'called directly', f'a retired row: {got[0]}')
        check(perf_index.counted(got) == got[1:], 'a retired row is not counted')
        check(perf_index.status_counts(got).startswith('1 100x') and '0 open' in perf_index.status_counts(got),
              f'counts without the retired row: {perf_index.status_counts(got)}')
        for broken, what in ((rows()[:1], 'without its replacement'), ([], 'with no row at all')):
            try:
                perf_index.retire(broken, retired)
                check(False, f'a retired row {what} passes')
            except SystemExit:
                pass
        path.write_text('f | through the ABI | called directly\n', encoding='utf-8')
        try:
            perf_index.retired_measures(path)
            check(False, 'a line without its version passes')
        except SystemExit:
            pass


def label(name, r, limits=None, stubs=()):
    return perf_index.index_row(name, 'through the ABI', r, 'a', limits or {}, set(stubs))


def main():
    console_form()
    retirement()
    key = ('XeCryptMd5', 'through the ABI')
    row = label('XeCryptMd5', measure(400.0), {key: limit(1.4)}, stubs={'XeCryptMd5'})
    check(row['limit'] == 'stub' and row['versus'] == 'stub', f'a stub original: {row["limit"]}, {row["versus"]}')
    check(row['speed'] is None and row['ceiling'] is None, 'a stub original has no speed and no ceiling')
    row = label('XeCryptMd5 (16 B)', measure(400.0), stubs={'XeCryptMd5'})
    check(row['limit'] == 'stub', f'a stub original matched by the name before the parenthesis: {row["limit"]}')
    row = label('XeCryptMd5', measure(400.0, versus='host', versus_ns=1000.0), stubs={'XeCryptMd5'})
    check(row['versus'] == 'host' and row['limit'] == '', f'a host comparison is not a stub: {row["limit"]}')

    key = ('Slow', 'through the ABI')
    row = label('Slow', measure(200.0), {key: limit(150.0)})
    check(row['limit'] == 'open (slower than the original)', f'slower than the original: {row["limit"]}')
    row = label('Slow', measure(200.0, versus='host'))
    check(row['limit'] == 'open (slower than the host)', f'slower than the host, no bound: {row["limit"]}')

    key = ('More', 'through the ABI')
    row = label('More', measure(200.0), {key: limit(150.0, 'does more work than the original')})
    check(row['limit'] == 'differs: does more work than the original', f'a stated difference: {row["limit"]}')

    key = ('Near', 'through the ABI')
    row = label('Near', measure(10.0), {key: limit(10.0 / perf_index.LIMIT_FACTOR)})
    check(row['limit'] == 'limit < 100x', f'at the factor: {row["limit"]}')
    row = label('Near', measure(10.0), {key: limit(10.0 / perf_index.LIMIT_FACTOR * 0.99)})
    check(row['limit'] == 'open', f'just beyond the factor: {row["limit"]}')
    row = label('Near', measure(10.0, versus_ns=950.0), {key: limit(9.0)})
    check(row['limit'] == 'at limit', f'within the factor, ceiling over 100: {row["limit"]}')

    row = label('Near', measure(10.0), {key: limit(10.0 * perf_index.BEATEN_FACTOR)})
    check(row['limit'] == 'limit < 100x', f'faster than its bound by the noise: {row["limit"]}')
    for versus_ns in (100.0, None):
        row = label('Near', measure(10.0, versus_ns=versus_ns), {key: limit(10.0 * perf_index.BEATEN_FACTOR * 1.01)})
        check(row['limit'] == perf_index.BEATEN_STATUS and row['ceiling'] is None,
              f'a bound the measure beats is no limit: {row["limit"]}, ceiling {row["ceiling"]}')

    row = label('Fast', measure(1.0, versus_ns=150.0), {('Fast', 'through the ABI'): limit(0.9)})
    check(row['limit'] == '100x', f'100x: {row["limit"]}')
    row = label('Plain', measure(10.0))
    check(row['limit'] == '', f'no bound: {row["limit"]}')
    key = ('Alone', 'through the ABI')
    row = label('Alone', measure(10.0, versus_ns=None), {key: limit(9.0)})
    check(row['limit'] == 'limit, no reference', f'a bound, no reference, within the factor: {row["limit"]}')
    row = label('Alone', measure(10.0, versus_ns=None), {key: limit(5.0)})
    check(row['limit'] == 'open', f'a bound, no reference, beyond the factor: {row["limit"]}')
    row = label('Alone', measure(10.0, versus_ns=None))
    check(row['limit'] == '', f'no bound, no reference: {row["limit"]}')
    counts = perf_index.status_counts([{'limit': s} for s in ('stub', 'open (slower than the host)', 'open', 'differs: x', '',
                                                              'limit, no reference', 'not bound')])
    check(counts == '0 100x, 0 limit < 100x, 0 at limit, 1 limit, no reference, 2 open, 1 differs, 1 stub, 1 not bound, 1 without a bound',
          f'counts: {counts}')

    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'host_crypt_bench_run1.txt'
        path.write_text('  XeCryptSha                           |     64 B |       62.2 |    0.0  0.000 | original      '
                        '487.1 | host      232.0\n  XeCryptBnQwNeModInv                  |      8 B |        6.3 |    0.0  '
                        '0.000 | -               0.0 | host        0.0\n', encoding='utf-8')
        got = dict(perf_index.crypt_rows(path))
        sha = got.get(('XeCryptSha', '64 bytes, without the ABI'), {})
        check(sha.get('ns') == 62.2 and sha.get('versus') == 'original' and sha.get('versus_ns') == 487.1,
              f'a host_crypt_bench row read back: {sha}')
        inv = got.get(('XeCryptBnQwNeModInv', '8 bytes, without the ABI'), {})
        check(inv.get('versus') is None and inv.get('versus_ns') is None, f'a row with nothing to compare with: {inv}')

    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'host_d3d_limit_bench_run1.txt'
        path.write_text('| Case | Title (ns) | Any360 (ns) | Any360 allocated | Floor (ns) |\n|---|---:|---:|---|---:|\n'
                        '| Field_SetRenderState_ZFunc | 1.500 | 1.250 | 0.00 B / 0.0000 | 1.000 |\n'
                        '| SetTexture | - | - | - | - |\n', encoding='utf-8')
        got = dict(perf_index.d3d_rows(path))
        z = got.get(('Field_SetRenderState_ZFunc', 'D3D native against the title'), {})
        check(z.get('ns') == 1.25 and z.get('versus_ns') == 1.5 and z.get('allocs') == 0.0,
              f'a host_d3d_limit_bench row read back: {z}')
        check(len(got) == 1, f'a row the bench could not time is left out: {sorted(got)}')
        check(any(p == 'host_d3d_limit_bench_run*.txt' for p, _ in perf_index.SOURCES), 'the host bench is a source')

    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'LIMITS.md'
        path.write_text('| Function | Measure | Any360 (ns) | Bound (ns) | Basis | Differs |\n|---|---|---|---|---|---|\n'
                        '| A | through the ABI | 5.0 | 2.0 | floor | |\n'
                        '| B | through the ABI | 9.0 | 2.0 | floor | writes the whole buffer |\n', encoding='utf-8')
        read = dict(perf_index.limit_rows(path))
        check(read[('A', 'through the ABI')]['differs'] == '', 'an empty Differs cell')
        check(read[('B', 'through the ABI')]['differs'] == 'writes the whole buffer', 'a Differs cell read back')

    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'sys_input_prompts_bench.txt'
        path.write_text('\ufeffsys_input_tests: GlyphQuery::For: 2.59 ns a call, 0.000 allocations and 0.0 bytes a call (0)\n'
                        'sys_input_tests: Map, 8 targets bound: 31.72 ns a sample, 0.500 allocations and 16.0 bytes a sample (0)\n'
                        'sys_input_tests: Slots (a pad, back): 7.67 ns a call, 0.000 allocations and 0.0 bytes a call (0)\n'
                        'host_prompts_tests: bound: 21.33 ns a call, 0.000 allocations and 0.0 bytes a call\n'
                        'sys_input_tests: 0 failing checks\n', encoding='utf-8')
        got = dict(perf_index.call_rows(path))
        check(len(got) == 4, f'only the timed lines are read: {sorted(got)}')
        check(got.get(('GlyphQuery::For', 'a call'), {}).get('ns') == 2.59, 'a line after a byte order mark, without a case')
        mapped = got.get(('InputMapper::Map', '8 targets bound'), {})
        check((mapped.get('ns'), mapped.get('allocs'), mapped.get('bytes')) == (31.72, 0.5, 16.0), f'a case read back: {mapped}')
        check(('Slots (a pad, back)', 'a call') in got, f'a comma within parentheses stays in the name: {sorted(got)}')
        check(got.get(("A title's prompt function", "bound to Any360's glyphs"), {}).get('versus', 0) is None, 'no original')

    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'xam_abi_bench_run1.txt'
        path.write_text('  XamEnumerate     |          - |       6.43       0.0    0.00 |         -\n'
                        '  XUsbcamReadFrame |          - |        4.6       0.0    0.00 |\n'
                        '  XamGetLanguage   |       70.0 |        2.0       0.0    0.00 |     35.0x\n'
                        '  BGRA 640x480 -> NV12 640x480 |          - |     500000       0.0    0.00 |\n'
                        '  NoSpeed          |       70.0 |        2.0       0.0    0.00 |\n', encoding='utf-8')
        got = dict(perf_index.abi_rows(path))
        check(sorted(n for n, _ in got) == ['XUsbcamReadFrame', 'XamEnumerate', 'XamGetLanguage'], f'ABI rows: {sorted(got)}')
        alone = got.get(('XamEnumerate', 'through the ABI'), {})
        check(alone.get('ns') == 6.43 and alone.get('versus') is None and alone.get('versus_ns') is None,
              f'a row without an original: {alone}')

    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / 'flush-G-crackdown-1.txt'
        line = '  LEAST|crackdown|826C6C48|{}|{}|7 fetches|read 12 words|4.59 ns alone|title {} ns, at most 16.3x|native {} ns, 0.96x, 17.0 times the least\n'
        path.write_text(line.format('no dirty bit', 0, 40.0, 20.0) + line.format('no dirty bit', 1, 50.0, 30.0) +
                        line.format('no dirty bit', 2, 90.0, 70.0) + line.format('both shaders, linked', 0, 900.5, 300.5) +
                        '  RANGE|crackdown|826C6C48|no dirty bit|3 states|at most 16.3 to 35.0x|title / native 0.70 to 1.73x|native 11.2 to 35.2 times the least\n',
                        encoding='utf-8')
        got = dict(perf_index.flush_rows(path))
        check(len(got) == 2, f'a flush row a kind of call: {sorted(got)}')
        idle = got.get(('D3D_FlushShaders (crackdown 826C6C48)', 'no dirty bit'), {})
        check((idle.get('ns'), idle.get('versus_ns')) == (30.0, 50.0), f'the medians of the states: {idle}')
        linked = got.get(('D3D_FlushShaders (crackdown 826C6C48)', 'both shaders, linked'), {})
        check((linked.get('ns'), linked.get('versus_ns')) == (300.5, 900.5), f'a kind with a comma: {linked}')

    print(f'tools/test_perf_index.py: {"all checks passed" if not FAILURES else f"{len(FAILURES)} failing"}')
    return 1 if FAILURES else 0


if __name__ == '__main__':
    sys.exit(main())
