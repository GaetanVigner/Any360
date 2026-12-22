#!/usr/bin/env python3
"""tools/library_progress.py and the library tracking it reads: the proof rule on made-up perf rows, the categories of
the library ranges' names, and the database kept consistent (every native in layer/sys/native.json has its record in
db/xdk_seed.json, every perf alias a seed record names exists in docs/perf/functions.json, and
db/platform_functions.json's library counts are the snapshot's, not typed). Exits 1 on a failure.

  python -I tools/test_library_progress.py
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import library_progress as lp  # noqa: E402

FAILURES = []


def check(condition, what):
    if not condition:
        FAILURES.append(what)
        print(f'FAIL: {what}')


def row(speed, limit=''):
    return {'function': 'f', 'speed': speed, 'limit': limit}


def test_proof_rule():
    check(lp.proof([]) == 'unmeasured', 'no row: unmeasured')
    check(lp.proof([row(120.0)]) == '100x', 'one measure at 120x: 100x')
    check(lp.proof([row(3.0, '100x')]) == '100x', 'a row labelled 100x: 100x')
    check(lp.proof([row(120.0), row(2.0, 'limit < 100x')]) == 'limit', '100x and limit-proved: limit')
    check(lp.proof([row(2.0, 'at limit'), row(1.5, 'limit, no reference')]) == 'limit', 'every measure at limit: limit')
    check(lp.proof([row(150.0), row(2.0, 'open')]) == 'open', 'one open measure: open')
    check(lp.proof([row(2.0, '')]) == 'open', 'no verdict: open')
    check(lp.proof([row(0.5, 'stub')]) == 'open', 'a stub: open')


def test_categories():
    expected = {
        'XDK D3D runtime': 'D3D runtime',
        'XDK D3DX and XGraphics (shader compiler)': 'D3DX / XGraphics',
        'C runtime (CRT)': 'CRT',
        'XAPI (Win32 layer over the kernel and XAM)': 'XAPI',
        'XDK audio (XAudio, XMA)': 'audio (XAudio, XMA)',
        'XDK Xbox Live and voice (XOnline, XHV)': 'Xbox Live and voice (XOnline, XHV)',
        'libpng 1.0.5 and zlib 1.1.4': 'libpng / zlib',
        'kernel import thunks': 'kernel import thunks',
        'Havok Physics': None,
    }
    for module, category in expected.items():
        check(lp.category_of(module) == category, f'category of {module!r}: {lp.category_of(module)!r}')


def test_perf_variants():
    index = {lp.norm('Clear (records)'): [row(2.0)], '~' + lp.norm('Clear'): [row(2.0)],
             lp.norm('Field_SetRenderState_Wrap1'): [row(1.2)]}
    check(lp.perf_rows('D3DDevice_Clear', None, index) == [row(2.0)], 'D3DDevice_Clear finds "Clear (records)"')
    check(lp.perf_rows('D3DDevice_SetRenderState_Wrap1', None, index) == [row(1.2)], 'a field setter finds Field_*')
    check(lp.perf_rows('D3DDevice_Swap', None, index) == [], 'no row: none')


def test_database():
    seed = json.loads((ROOT / 'db' / 'xdk_seed.json').read_text(encoding='utf-8'))['functions']
    names = {f['name'] for f in seed}
    native = json.loads((ROOT / 'layer' / 'sys' / 'native.json').read_text(encoding='utf-8'))['xdk']
    for name in native:
        check(name in names, f'native {name!r} has no record in db/xdk_seed.json')
    perf = {lp.norm(r['function']) for r in json.loads((ROOT / 'docs' / 'perf' / 'functions.json').read_text(encoding='utf-8'))}
    for f in seed:
        for alias in f.get('perf', []):
            check(lp.norm(alias) in perf, f'{f["name"]}: perf alias {alias!r} is not in docs/perf/functions.json')
        check(f.get('library'), f'{f["name"]}: no library')
    snapshot = json.loads(lp.SNAPSHOT.read_text(encoding='utf-8'))
    platform = json.loads(lp.PLATFORM.read_text(encoding='utf-8'))
    for title, t in snapshot['titles'].items():
        counts = platform['titles'].get(title, {}).get('counts', {})
        for category, c in t['counts'].items():
            check(counts.get(category) == [c['total'], c.get('bound', 0)],
                  f'{title} {category}: platform_functions {counts.get(category)} is not the snapshot\'s '
                  f'[{c["total"]}, {c.get("bound", 0)}] (run python -I tools/library_progress.py)')
        check(len(t['bound']) == sum(c.get('bound', 0) for c in t['counts'].values()),
              f'{title}: the bound list and the counts differ')


def main():
    test_proof_rule()
    test_categories()
    test_perf_variants()
    test_database()
    print('library_progress tests: ' + ('FAILED' if FAILURES else 'passed'))
    return 1 if FAILURES else 0


if __name__ == '__main__':
    sys.exit(main())
