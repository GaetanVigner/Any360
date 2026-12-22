#!/usr/bin/env python3
"""tools/library_progress.py and the library tracking it reads: the proof rule on made-up perf rows, the categories of
the library and middleware ranges' names (every range of every title has one, and no two ranges of a title overlap),
and the database kept consistent (every native in layer/sys/native.json has its record in db/xdk_seed.json, every perf alias a seed record names exists in docs/perf/functions.json, and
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
        'zlib 1.2.3': 'libpng / zlib',
        'zlib 1.1.x': 'libpng / zlib',
        'libpng 1.2.35': 'libpng / zlib',
        'Havok Physics': 'Havok',
        'Havok Physics 5.5.0': 'Havok',
        'Lua': 'Lua',
        'Lua 5.1 (VM, parser, standard libraries)': 'Lua',
        'Bink video': 'Bink',
        'CRI Audio 2.02.11, criHeap 0.84.01 and CRI Base 1.00.04 (CRIWARE)': 'CRI',
        'FMOD Ex 4.12 (with Ogg Vorbis)': 'FMOD',
        'PhysX (NVIDIA physics)': 'PhysX',
        'game code (lua_wrapper)': None,
    }
    for module, category in expected.items():
        check(lp.category_of(module) == category, f'category of {module!r}: {lp.category_of(module)!r}')
    check(lp.category_of('SpeedTree', 'middleware') == 'other middleware', 'an unnamed middleware: other middleware')
    check(lp.category_of('SpeedTree') is None, 'a library-kind range of no category: None')
    check(lp.category_of('CRI Audio', 'middleware') == 'CRI', 'CRI Audio is CRI, not XDK audio')
    for name in lp.MIDDLEWARE:
        check(name not in lp.CATEGORIES, f'{name}: a middleware category is not a platform one')
    for title in sorted(p.parent.name for p in (ROOT / 'titles').glob('*/modules.json')):
        for m in json.loads((ROOT / 'titles' / title / 'modules.json').read_text(encoding='utf-8'))['modules']:
            if m['kind'] == 'middleware':
                check(lp.category_of(m['name'], m['kind']) in lp.MIDDLEWARE + lp.CATEGORIES,
                      f'{title} {m["name"]!r}: middleware without a category')
            if m['kind'] == 'library':
                check(lp.category_of(m['name'], m['kind']) in lp.CATEGORIES,
                      f'{title} {m["name"]!r}: a library range is not in a platform category')


def test_modules_disjoint():
    for title in sorted(p.parent.name for p in (ROOT / 'titles').glob('*/modules.json')):
        ranges = sorted((int(m['start'], 16), int(m['end'], 16), m['name'])
                        for m in json.loads((ROOT / 'titles' / title / 'modules.json').read_text(encoding='utf-8'))['modules']
                        if m['kind'] != 'game')
        for (a, b, n), (c, d, o) in zip(ranges, ranges[1:]):
            check(b <= c, f'{title}: {n!r} {a:08X}-{b:08X} overlaps {o!r} {c:08X}-{d:08X}')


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
        check(platform['titles'].get(title, {}).get('middleware', {}) == t.get('middleware', {}),
              f'{title}: platform_functions middleware counts are not the snapshot\'s (run python -I tools/library_progress.py)')
        check(all(c in lp.MIDDLEWARE for c in t.get('middleware', {})), f'{title}: unknown middleware category')
        check(len(t['bound']) == sum(c.get('bound', 0) for c in t['counts'].values()),
              f'{title}: the bound list and the counts differ')


def test_build_bindings():
    import tempfile
    with tempfile.TemporaryDirectory(dir=ROOT / 'tools') as tmp:
        repo = Path(tmp)
        (repo / 'src').mkdir()
        build = repo / 'out' / 'build'
        build.mkdir(parents=True)
        (build / 't_xdk_crt.cpp').write_text(
            'ANY360_XDK_BIND(82990830, CrtMemcpy)  // memcpy\n'
            'ANY360_XDK_BIND_WITH(8298F378, CrtParseNative, &kParse_8298F378)\n'
            '// ANY360_XDK_BIND is the macro\n', encoding='utf-8')
        (build / 't_xapi_fibers.cpp').write_text('ANY360_XDK_BIND(82754CD0, XapiCreateFiber)  // CreateFiber\n',
                                                  encoding='utf-8')
        (build / 't_other.cpp').write_text('ANY360_XDK_BIND(82000000, NotScanned)\n', encoding='utf-8')
        bound = lp.build_bindings({'port_src': [str(repo / 'src')]})
        check(bound.get(0x82990830, {}).get('name') == 'memcpy', 'a bind line\'s comment names it')
        check(bound.get(0x8298F378, {}).get('handler') == 'CrtParseNative', 'ANY360_XDK_BIND_WITH is counted')
        check(bound.get(0x8298F378, {}).get('name') == 'CrtParseNative', 'an unnamed bind is named by its handler')
        check(0x82754CD0 in bound, 'the xapi generator\'s file is scanned')
        check(0x82000000 not in bound, 'only the generators\' files are scanned')
        check(len(bound) == 3, f'3 generated bindings, not {len(bound)}')
    for title in ('burnoutparadise', 'gta4', 'fable2', 'forza2', 'farcry3', 'sonic06'):
        cfg = json.loads((ROOT / 'titles' / title / 'progress.json').read_text(encoding='utf-8'))
        build = [Path(s).parent / 'out' / 'build' for s in cfg.get('port_src', [])]
        if any(b.exists() and any(b.glob('*_xdk_crt.cpp')) for b in build):
            check(lp.build_bindings(cfg), f'{title}: its build\'s xdk_crt bindings are not found')


def main():
    test_proof_rule()
    test_categories()
    test_modules_disjoint()
    test_perf_variants()
    test_build_bindings()
    test_database()
    print('library_progress tests: ' + ('FAILED' if FAILURES else 'passed'))
    return 1 if FAILURES else 0


if __name__ == '__main__':
    sys.exit(main())
