#!/usr/bin/env python3
"""tools/library_progress.py and the library tracking it reads: the proof rule on made-up perf rows, the categories of
the library and middleware ranges' names (every range of every title has one, and no two ranges of a title overlap),
the natives a title is ready to bind, and the database kept consistent (every native in layer/sys/native.json has its record in db/xdk_seed.json, every perf alias a seed record names exists in docs/perf/functions.json, and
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


def test_bind_forms():
    import inventory
    files = [('a.cpp', 'CRACKDOWN_BIND(826BC568, SwapPacket)\n'
                       'ANY360_XDK_BIND_XAUDIO_MIX(823F29A8, 0x829F102C, 0x82997D54, kFused)\n'
                       'ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_DXT1(82B8C1C8, kHuffman)\n'
                       'SIMPSONS_BIND_RING(824572F8, 2, SegmentSubmitOrOriginal)\n'
                       'TDU_BIND_D3D_DRAW(82680758, DrawIndexed)\n'
                       '#define ANY360_XDK_BIND_XAUDIO_MIX(address, voice, table, madd) \\\n'
                       '// D3D_BlockOnFence 8868F568 (pending)\n')]
    bound = inventory.bindings_in(files)
    check(set(bound) == {0x826BC568, 0x823F29A8, 0x82B8C1C8, 0x824572F8, 0x82680758},
          f'every bind form is read, and only those: {sorted(hex(a) for a in bound)}')
    check(bound.get(0x826BC568, {}).get('handler') == 'SwapPacket', 'a handler argument names the handler')
    check(bound.get(0x823F29A8, {}).get('handler') == 'ANY360_XDK_BIND_XAUDIO_MIX', 'a one-native macro names it')
    check(bound.get(0x82B8C1C8, {}).get('handler') == 'ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_DXT1',
          'a build constant is not a handler')
    generated = lp.generated_lines('ANY360_XDK_BIND(82990830, CrtMemcpy)  // memcpy\n'
                                   'ANY360_XDK_BIND_WITH(8298F378, CrtParseNative, &kParse_8298F378)\n'
                                   '// ANY360_XDK_BIND(82000000, Example) in a comment\n', 't_xdk_crt.cpp')
    check(generated.get(0x82990830, {}).get('name') == 'memcpy', 'a bind line\'s comment names it')
    check(generated.get(0x8298F378, {}).get('name') == 'CrtParseNative', 'an unnamed bind is named by its handler')
    check(set(generated) == {0x82990830, 0x8298F378}, 'a commented bind line is not a binding')
    calls = lp.generator_calls([('CMakeLists.txt',
                                 'any360_bind_xdk_crt(t "${CMAKE_CURRENT_SOURCE_DIR}/generated/default")\n'
                                 'any360_bind_xdk_crt(t ${G} 82001000 82002000)\n'
                                 '  any360_bind_d3d_textures(t "${G}")\n'
                                 'any360_bind_xdk_crt(guest_dll "${D}" MODULE)\n'
                                 '# any360_bind_xapi_fibers(t ${G}) is not called\n'
                                 'any360_bind_d3d_gpu_wait(t ${G})\n')])
    check(calls == [('any360_bind_xdk_crt', 'default', False, []), ('any360_bind_xdk_crt', '${G}', False, ['82001000', '82002000']),
                    ('any360_bind_d3d_textures', '${G}', False, []), ('any360_bind_xdk_crt', '${D}', True, []),
                    ('any360_bind_d3d_gpu_wait', '${G}', False, [])],
          f'every generator call with its folder and MODULE, not a comment: {calls}')


def test_pending_forms():
    header = ('ANY360_XDK_CRT_HANDLER(CrtFloorNative, kFloor, crt::Floor, false)\n'
              'ANY360_XDK_CRT_HANDLER(CrtWcsicmpNative, kWcsicmp, crt::Wcsicmp, true)\n'
              'inline void CrtExpNative(PPCContext& ctx, uint8_t* base, GuestFunction original, const B* build) {\n'
              '  if (g_mode == Mode::kNative) [[likely]] {\n    if (g_unchecked && crt::Exp(ctx, *build)) return;\n'
              '    original(ctx, base);\n    return;\n  }\n}\n'
              'inline void CrtParseNative(PPCContext& ctx, uint8_t* base, GuestFunction original, const P* build) {\n'
              '  if ((!build->wide64 || g_unchecked) && crt::Parse(ctx, *build)) return;\n}\n'
              'inline void CrtMemcpy(PPCContext& ctx, uint8_t* base, GuestFunction original) {\n'
              '  if (crt::Memcpy(ctx)) return;\n}\n')
    source = ('void XMemDecompressStream(PPCContext& ctx, uint8_t* base, GuestFunction original) {\n'
              '  if (mode == Mode::kOriginal || (mode == Mode::kNative && !g_unchecked)) {\n    original(ctx, base);\n  }\n}\n')
    handlers = lp.pending_handlers([header, source])
    check(handlers == {'CrtFloorNative': 'unchecked', 'CrtExpNative': 'unchecked', 'CrtParseNative': 'wide64',
                       'XMemDecompressStream': 'unchecked'}, f'the handlers waiting for unchecked: {handlers}')
    port = [('r.cpp', 'REXCVAR_DEFINE_BOOL(t_ready, false, "Any360", "x");\n'
                      'REXCVAR_DEFINE_BOOL(t_ring, false, "Any360", "x");\n'
                      'REXCVAR_DEFINE_BOOL(t_on, true, "Any360", "x");\n'
                      'bool ReadyOn() {\n  static const bool on = REXCVAR_GET(t_ready);\n  return on;\n}\n'
                      'bool RingOn() {\n  if (!ReadyOn() || !REXCVAR_GET(t_ring)) return false;\n  return true;\n}\n'
                      'bool OnOn() {\n  return REXCVAR_GET(t_on);\n}\n'
                      '#define T_BIND_READY(address, handler) \\\n  extern "C" void sub_##address(PPCContext& ctx, uint8_t* base) { \\\n'
                      '    if (!ReadyOn()) return __imp__sub_##address(ctx, base); \\\n  }\n'
                      '#define T_BIND_RING(address, index, handler) \\\n    if (!RingOn()) return __imp__sub_##address(ctx, base);\n'
                      '#define T_BIND_ON(address, handler) \\\n    if (!OnOn()) return __imp__sub_##address(ctx, base);\n'
                      '#define T_BIND_ODD(address, handler) \\\n    if (!Unknown()) return __imp__sub_##address(ctx, base);\n'
                      '#define T_BIND_D3D(address, handler) \\\n    if (!REXCVAR_GET(t_ring)) return __imp__sub_##address(ctx, base);\n'
                      '#define T_BIND_D3D_ON(address, handler) \\\n    if (!REXCVAR_GET(t_on)) return __imp__sub_##address(ctx, base);\n'
                      '#define T_BIND(address, handler) handler(ctx, base)\n')]
    gates = lp.port_gates(port)
    check(gates == {'T_BIND_READY': 't_ready', 'T_BIND_RING': 't_ring', 'T_BIND_ODD': '?', 'T_BIND_D3D': 't_ring'},
          f'the port macros behind a cvar off by default, or unread; not one on by default: {gates}')
    reason = lambda e: lp.pending_reason(e, handlers, gates)  # noqa: E731
    check(reason({'macro': 'T_BIND_ON', 'handler': 'CrtMemcpy'}) == '', 'a gate on by default runs')
    check(reason({'macro': 'T_BIND_READY', 'handler': 'CrtMemcpy'}) == 't_ready', 'a port gate names its cvar')
    check(reason({'macro': 'T_BIND_ODD', 'handler': 'CrtMemcpy'}) == '?', 'a gate that cannot be read is not in use')
    check(reason({'macro': 'ANY360_XDK_BIND', 'handler': 'CrtFloorNative'}) == 'any360_xdk_unchecked',
          'a CRT handler checked false waits')
    check(reason({'handler': '::any360::host::rexglue::xdk::CrtExpNative'}) == 'any360_xdk_unchecked',
          'a namespaced handler is read by its name')
    check(reason({'handler': 'CrtParseNative', 'build': '0x82BA0000, true, 3, 4, 5, -1, 10, 1, 24'}) == 'any360_xdk_unchecked',
          'a wide64 parse build waits')
    check(reason({'handler': 'CrtParseNative', 'build': '0x82BA0000, false, 3, 4, 5, -1, 10, 1, 24'}) == '',
          'a 32-bit parse build runs')
    check(reason({'handler': 'CrtParseNative', 'build': ''}) == '?', 'a parse build that cannot be read is not in use')
    check(reason({'handler': 'CrtMemcpy'}) == '', 'a handler with no switch runs')
    check(lp.generated_lines('static const ::a::CrtParseBuild kParse_82000010{0x82BA0000, true, 3};\n'
                             'CRACKDOWN_BIND_ANY360_WITH(82000020, CrtParseNative, &kParse_82000010)\n', 'src.cpp')
          [0x82000020]['build'] == '0x82BA0000, true, 3', 'a port\'s own bind line finds its build constant too')
    check(lp.generated_lines('static const ::a::CrtParseBuild kParse_82000010{0x82BA0000, true, 3};\n'
                             'ANY360_XDK_BIND_WITH(82000010, CrtParseNative, &kParse_82000010)\n', 'x.cpp')
          [0x82000010]['build'] == '0x82BA0000, true, 3', 'a generated bind keeps its build constant')


def test_published_tree():
    import subprocess
    import tempfile
    with tempfile.TemporaryDirectory(dir=ROOT / 'tools') as tmp:
        repo = Path(tmp)
        run = lambda *a: subprocess.run(['git', '-C', str(repo), *a], capture_output=True, check=True)  # noqa: E731
        run('init', '-q', '-b', 'main')
        (repo / 'src').mkdir()
        (repo / 'src' / 'b.cpp').write_text('CRACKDOWN_BIND(82000100, A)\n', encoding='utf-8')
        (repo / 'CMakeLists.txt').write_text('any360_bind_xdk_crt(t ${G})\n', encoding='utf-8')
        run('add', '-A')
        run('-c', 'user.name=t', '-c', 'user.email=t@t', 'commit', '-q', '-m', 'published')
        run('update-ref', 'refs/remotes/origin/main', 'HEAD')
        run('checkout', '-q', '-b', 'work')
        (repo / 'src' / 'b.cpp').write_text('CRACKDOWN_BIND(82000100, A)\nCRACKDOWN_BIND(82000200, B)\n', encoding='utf-8')
        (repo / 'src' / 'c.cpp').write_text('CRACKDOWN_BIND(82000300, C)\n', encoding='utf-8')
        tree = lp.published({'port_src': [str(repo / 'src')]})
        import inventory
        check(tree is not None and set(inventory.bindings_in(tree['src'])) == {0x82000100},
              'the published branch is read, not the working tree nor a branch')
        check(tree is not None and tree['ref'] == 'origin/main' and tree['commit'], 'the commit read is recorded')
        check(tree is not None and lp.generator_calls(tree['cmake']) == [('any360_bind_xdk_crt', '${G}', False, [])],
              'the published CMake files are read')
        check(lp.published({'port_src': [str(repo / 'src')], 'port_ref': 'fork/main'}) is None,
              'a ref that is not here gives no tree')


def test_compiled_code():
    import inventory
    import subprocess
    import tempfile
    from compiled_code import compiled, undefined_macros

    def left(text):
        return ''.join(line for line in compiled(text, {'NEVER'}).split('\n') if not line.startswith('#'))
    for text, kept in (('#ifdef NEVER\na\n#else\nb\n#endif\nc', 'bc'), ('#if defined(NEVER) // x\na\n#endif\nb', 'b'),
                       ('#ifndef NEVER\na\n#else\nb\n#endif', 'a'), ('#if 0\na\n#elif PORT\nb\n#else\nc\n#endif', 'bc'),
                       ('#if PORT\na\n#else\nb\n#endif', 'ab'), ('#if defined(NEVER) && PORT\na\n#endif\nb', 'b'),
                       ('#if defined(NEVER) || PORT\na\n#endif', 'a'), ('#if (NEVER + 1) > 0\na\n#endif', 'a'),
                       ('#if NEVER\n#if PORT\na\n#else\nb\n#endif\nc\n#endif\nd', 'd')):
        check(left(text) == kept, f'compiled code of {text!r}: {left(text)}')
    check(compiled('#if 0\r\nab\r\n#endif\r\n', set()) == '#if 0\r\n\r\n#endif\r\n', 'the line endings are kept')
    text = ('#define HERE 1\n#ifdef HERE\n#endif\n#if defined(NEVER)\nPORT_BIND(82000100, A)\n#endif\n#if BY_CMAKE\n'
            'PORT_BIND(82000200, B)\n#endif\n#ifdef _WIN32\nPORT_BIND(82000300, C)\n#endif\n')
    with tempfile.TemporaryDirectory(dir=ROOT / 'tools') as tmp:
        repo = Path(tmp)
        run = lambda *a: subprocess.run(['git', '-C', str(repo), *a], capture_output=True, check=True)  # noqa: E731
        run('init', '-q', '-b', 'main')
        (repo / 'src').mkdir()
        (repo / 'src' / 'a.cpp').write_text(text, encoding='utf-8')
        (repo / 'notes.md').write_text('NEVER is never compiled in\n', encoding='utf-8')
        (repo / 'CMakeLists.txt').write_text('target_compile_definitions(t PRIVATE BY_CMAKE=1)\n', encoding='utf-8')
        run('add', '-A')
        run('-c', 'user.name=t', '-c', 'user.email=t@t', 'commit', '-q', '-m', 'published')
        run('update-ref', 'refs/remotes/origin/main', 'HEAD')
        check(undefined_macros([text], repo / 'src', 'origin/main') == {'NEVER'} == undefined_macros([text], repo / 'src'),
              'a macro defined nowhere, at a commit and on disk')
        tree = lp.published({'port_src': [str(repo / 'src')]})
        check(set(inventory.bindings_in(tree['src'])) == {0x82000200, 0x82000300}, 'a bind never compiled in is not read')
    check(undefined_macros([text], ROOT / 'no such folder') == set(), 'nothing is left out when git cannot say')


def test_unproven():
    unproven = [{'address': '0x82000000', 'name': 'strchr', 'reason': 'not called'}]
    snapshot = {'_comment': 'c', 'titles': {'t': {'date': 'd', 'repo': 'r', 'counts': {}, 'middleware': {},
                                                  'unproven': unproven, 'bound': [], 'pending': []}}}
    check(json.loads(lp.dump_snapshot(snapshot))['titles']['t']['unproven'] == unproven,
          'a title\'s unproven binds are kept in the snapshot')
    check(lp.crt_handler_flags('ANY360_XDK_CRT_BUILD_HANDLER(CrtA, kA, x::ABuild, crt::A(ctx, *build),\n'
                               '                             false)\nANY360_XDK_CRT_HANDLER(CrtB, kB, crt::B, true)\n')
          == {'CrtA': False, 'CrtB': True}, 'both CRT handler macros give their checked flag')


def made_up_native(name, address, proven_in=(), state='to_prove', slower_in=(), wrong_for=(), speeds=(), bind=True):
    return {'native': name, 'state': state, 'known_in': {'t': address} if address else {'other': '0x82000000'},
            'proven_in': list(proven_in), 'slower_in': list(slower_in), 'wrong_for': list(wrong_for),
            'proofs': [{'title': 't', 'speed': s, 'version': v, 'date': '2026-01-01'} for v, s in speeds],
            **({'bind': ['ANY360_XDK_BIND(<address>, X)']} if bind else {'in': ['parent']})}


def test_ready_natives():
    import inventory
    natives = [
        made_up_native('unbound proven', '0x82001000', proven_in=['t'], state='proven'),
        made_up_native('unbound to prove', '0x82001010', proven_in=['other'], state='proven'),
        made_up_native('faster since', '0x82001020', speeds=[('0.1.9', 0.5), ('0.1.10', 2.0)]),
        made_up_native('bound', '0x82001030'),
        made_up_native('waiting for its check', '0x82001040'),
        made_up_native('slower by a finding', '0x82001050', slower_in=['t']),
        made_up_native('slower by its latest proof', '0x82001060', speeds=[('0.1.9', 2.0), ('0.1.10', 0.9)]),
        made_up_native('wrong there', '0x82001070', wrong_for=['t']),
        made_up_native('title code', '0x82001080', state='title_code'),
        made_up_native('covered', '0x82001090'),
        made_up_native('pacing', '0x820010A0'),
        made_up_native('not worth', '0x820010B0'),
        made_up_native('unknown address', None),
        made_up_native('in the game range', '0x82009000'),
        made_up_native('in a middleware', '0x82005000'),
        made_up_native('no bind line', '0x820010C0', bind=False),
    ]
    at = lambda a: {'address': a, 'category': 'CRT', 'name': '', 'handler': ''}  # noqa: E731
    snapshot = {'titles': {'t': {'date': 'd', 'repo': 'r', 'counts': {}, 'bound': [at('0x82001030')],
                                 'pending': [at('0x82001040')]}}}
    stored = {'categories': [], 'titles': {'t': {
        'counts': {}, 'ready': ['bound'], 'covered': ['covered'],
        'pacing': {'owner': 'o', 'functions': ['pacing']}, 'not_worth': [{'name': 'not worth', 'why': 'w'}]}}}
    written = []

    class Platform:
        def write_text(self, text, encoding):
            written.append(text)
    real = lp.load, lp.PLATFORM, inventory.load_modules
    lp.PLATFORM = Platform()
    lp.load = lambda path, default=None: (stored if path is lp.PLATFORM else
                                          {'natives': natives} if path.name == 'natives.json' else default)
    inventory.load_modules = lambda title: [(0x82001000, 0x82002000, 'C runtime (CRT)', 'library'),
                                            (0x82005000, 0x82006000, 'Havok Physics', 'middleware')]
    try:
        lp.write_platform({}, snapshot)
        lp.write_platform({'t': {}}, snapshot)
    finally:
        lp.load, lp.PLATFORM, inventory.load_modules = real
    title = json.loads(written[-1])['titles']['t']
    check(title['ready'] == [{'name': 'faster since', 'address': '0x82001020', 'proven': False},
                             {'name': 'unbound proven', 'address': '0x82001000', 'proven': True},
                             {'name': 'unbound to prove', 'address': '0x82001010', 'proven': False}],
          f'ready: what the title can bind and does not, with its proof there: {title["ready"]}')
    check(title.get('ready_left_out') == {'no_address': 1, 'not_recorded': 2, 'slower': 2, 'wrong': 1},
          f'what is left out, by reason: {title.get("ready_left_out")}')
    import native_roadmap
    line = native_roadmap.ready_line('t', title)
    check(line.startswith('- **t** (3). Proven (1): unbound proven. To prove (2): faster since, unbound to prove.'),
          f'the roadmap says what needs a verify run: {line}')


def main():
    test_ready_natives()
    test_proof_rule()
    test_categories()
    test_modules_disjoint()
    test_perf_variants()
    test_bind_forms()
    test_pending_forms()
    test_unproven()
    test_published_tree()
    test_compiled_code()
    test_database()
    print('library_progress tests: ' + ('FAILED' if FAILURES else 'passed'))
    return 1 if FAILURES else 0


if __name__ == '__main__':
    sys.exit(main())
