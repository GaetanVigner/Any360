#!/usr/bin/env python3
"""tools/native_catalogue.py and tools/native_port.py: every handler of the code is in the catalogue, every bind line
names what the code has, the generated files are up to date, and a port's three lists.

    python -I tools/test_native_catalogue.py
"""
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_catalogue as nc
import native_port

CODE = {'macros': {'ANY360_XDK_BIND': 2, 'ANY360_XDK_BIND_WITH': 3, 'ANY360_D3D_BIND': 2, 'ANY360_XDK_BIND_XAUDIO_MIX': 4,
                   'ANY360_ENGINE_BIND_X': 1},
        'named': {'ANY360_XDK_BIND_XAUDIO_MIX': 'XAudioMix'}, 'handlers': {'CrtFloor', 'XAudioMix'},
        'state': {'CullMode', 'Field<kFillMode>', 'SetShader<false>'}, 'draw': {'ClearOrOriginal', 'LinkWith'},
        'engine': {'ANY360_ENGINE_BIND_X'}}
SPACE = '::any360::host::rexglue::xdk::d3d_state::'
LINES = {'floor': 'ANY360_XDK_BIND(<address>, CrtFloor)',
         'mix': 'ANY360_XDK_BIND_XAUDIO_MIX(<address>, <lock>, <fill step>, <kFused or kSplit>)',
         'cull': f'ANY360_XDK_BIND(<address>, D3dState<{SPACE}CullMode>)',
         'fill': f'ANY360_XDK_BIND(<address>, D3dState<{SPACE}Field<any360::xdk::d3d_fields::kFillMode>>)',
         'shader': f'ANY360_XDK_BIND(<address>, D3dState<{SPACE}SetShader<false>>)',
         'clear': 'ANY360_D3D_BIND(<address>, ClearOrOriginal)', 'link': 'ANY360_D3D_BIND(<address>, LinkWith<<first register>, 20>)', 'engine': 'ANY360_ENGINE_BIND_X(<address>)'}


def case(lines=None, left=(), rows=None, **changes):
    lines = {**LINES, **(lines or {})}
    natives = [{'native': n, 'bind': [l], **changes.get(n, {})} for n, l in lines.items() if l]
    rows = rows or [{'name': n, 'any360': 'native'} for n in lines]
    return nc.problems(rows, {'settings': {}, 'natives': natives, 'handlers_without_entry': list(left)}, CODE)


def expect(found, *texts):
    assert len(found) == len(texts), found
    for t in texts:
        assert any(t in f for f in found), (t, found)


def test_bind_lines():
    expect(case())
    expect(case({'floor': 'ANY360_XDK_BOND(<address>, CrtFloor)'}), 'no macro ANY360_XDK_BOND', 'CrtFloor: a handler with no native')
    expect(case({'cull': f'ANY360_XDK_BIND(<address>, D3dState<{SPACE}CulMode>)'}), 'no handler or kind CulMode',
           'CullMode: a handler with no native')
    expect(case({'mix': 'ANY360_XDK_BIND_XAUDIO_MIX(<address>, <lock>)'}), 'takes 4 arguments, not 2', 'XAudioMix: a handler with no native')
    expect(case({'clear': 'ANY360_XDK_BIND(<address>, ClearOrOriginal)'}), 'no handler or kind', 'ClearOrOriginal: a handler')


def test_every_handler_has_an_entry():
    rows = [{'name': n, 'any360': 'native'} for n in LINES if n != 'engine']
    expect(case({'engine': None}, rows=rows), 'ANY360_ENGINE_BIND_X: a handler with no native')
    expect(case({'engine': None}, rows=rows, left=[{'handler': 'ANY360_ENGINE_BIND_X', 'why': 'x'}]))
    expect(case(left=[{'handler': 'Gone', 'why': 'x'}]), 'Gone: in handlers_without_entry, not in the code')


def test_database_and_bindings_agree():
    rows = [{'name': n, 'any360': 'native'} for n in LINES]
    expect(case(rows=rows + [{'name': 'new', 'any360': 'native'}]), 'new: a native with no entry')
    expect(case(rows=rows[1:] + [{'name': 'floor', 'any360': 'todo'}]), 'floor: in db/native_bindings.json, not a native')
    expect(case(floor={'settings': ['x']}), 'setting x not described')


def test_code_kinds():
    kinds = nc.state_kinds('namespace d3d_state {\ntemplate <class K>\nstruct Base {\n  kFunction = 1;\n};\n'
                           'struct A : Base<1> {};\nstruct Helper {\n  int x;\n};\nstruct B {\n  x kFunction = 2;\n};\n'
                           'template <bool k>\nstruct C {\n  x kFunction = 2;\n};\nusing D = RenderStateField<1>;\n}')
    assert kinds == {'A', 'B', 'C<false>', 'C<true>', 'D'}, kinds


def entries():
    rows = [{'name': 'floor', 'library': 'CRT', 'any360': 'native', 'titles': {'a': '0x82000010', 'b': '0x82000020'}},
            {'name': 'cull', 'library': 'D3D', 'any360': 'native', 'titles': {'a': '0x82000030'}},
            {'name': 'get', 'library': 'D3D', 'any360': 'title_code', 'titles': {'a': '0x82000040'}},
            {'name': 'mix', 'library': 'XAudio', 'any360': 'native', 'titles': {'a': '0x82000050'}},
            {'name': 'later', 'library': 'CRT', 'any360': 'todo', 'titles': {}}]
    bindings = {'natives': [{'native': 'floor', 'bind': [LINES['floor']]},
                            {'native': 'cull', 'bind': [LINES['cull']]}, {'native': 'get', 'bind': [LINES['cull']]},
                            {'native': 'mix', 'bind': [LINES['mix']], 'generator': 'python -I tools/x.py <title>'}]}

    def proof(native, title, address, version):
        return {'native': native, 'title': title, 'address': address, 'kind': 'verify', 'count': 'only', 'compared': 5,
                'declined': 0, 'different': 0, 'version': version, 'date': '2026-12-24', 'evidence': 'x'}
    proofs = {'proofs': [proof('floor', 'a', '0x82000010', '0.1.19'), proof('cull', 'a', '0x82000030', '0.1.19')],
              'findings': [{'native': 'mix', 'title': 'a', 'kind': 'wrong', 'fixed': 'no', 'note': 'another form', 'evidence': 'x'}]}
    return nc.catalogue(rows, [{'name': r['name']} for r in rows], bindings, proofs, {
        'floor': ['unknown', '0.1.25', 'FloorBits'], 'cull': ['0.1.3', '0.1.19', 'CullMode'],
        'mix': ['0.1.3', '0.1.25', 'file x.h']}, {}, {'cull': ['mode_control'], 'floor': []})


def test_states():
    e = {x['native']: x for x in entries()}
    assert set(e) == {'floor', 'cull', 'get', 'mix'}
    assert e['cull']['state'] == 'proven' and e['cull']['proven_in'] == ['a'] and e['cull']['layout'] == ['mode_control']
    assert e['floor']['state'] == 'proven_before_change' and not e['floor']['proven_in']
    assert e['floor']['proven_before_change_in'] == ['a'] and e['floor']['proofs'][0]['before'] == '0.1.25'
    assert e['get']['state'] == 'title_code'
    assert e['mix']['wrong_for'] == ['a'] and e['mix']['state'] == 'to_prove'
    assert e['mix']['perf'] == {'measured': False, 'limit': 'unmeasured'}
    text = nc.page(list(e.values()), {})
    assert '4 natives: 1 proven' in text and 'a (wrong)' in text and 'a (before its last change, 0.1.25)' in text
    assert text.index('A proof in one title proves nothing in another') < text.index('4 natives')


def test_what_a_change_leaves_of_a_proof():
    proof = {'version': '0.1.20'}
    assert nc.standing(proof, '0.1.20', 'Floor') == {} and nc.standing(proof, '0.1.21', 'Floor') == {'before': '0.1.21'}
    for found in (nc.standing(proof, '0.1.21', 'file x.h'), nc.standing({'version': 'unknown'}, '0.1.2', 'Floor'),
                  nc.standing(proof, 'unknown', 'unknown')):
        assert set(found) == {'review'}, found


def test_no_effect_changes():
    found = nc.load(nc.BINDINGS).get('no_effect', [])
    versions = nc.commit_versions()
    assert found and not nc.no_effect_problems(found, versions), nc.no_effect_problems(found, versions)
    good = found[0]
    for change, text in (({'commit': '0' * 40}, 'no commit'), ({'version': '0.1.1'}, 'came in'), ({'reason': ' '}, 'no reason'),
                         ({'definition': 'XAudioXmaSubmitStack'}, 'does not touch it'), ({'file': 'gone.h'}, 'no file'),
                         ({'commit': good['commit'][:6]}, 'no commit')):
        expect(nc.no_effect_problems([{**good, **change}], versions), text)
    expect(nc.no_effect_problems([good, good], versions), 'entered twice')
    bindings, code = nc.load(nc.BINDINGS), nc.code_kinds()
    one = [b for b in bindings['natives'] if b['native'] == good['native']]
    with_it = nc.code_changes({**bindings, 'natives': one}, code, versions)[good['native']][0]
    without = nc.code_changes({**bindings, 'natives': one, 'no_effect': []}, code, versions)[good['native']][0]
    assert nc.native_proofs.version(with_it) < nc.native_proofs.version(without) == nc.native_proofs.version(good['version']), (
        with_it, without)


def test_port_lists():
    report = {'cull': {'state': 'recognised', 'address': '0x82000060', 'level': 'exact'},
              'floor': {'state': 'ambiguous', 'addresses': ['0x82000070', '0x82000080']}}

    def names(title, unread=()):
        return {k: {n['native']: (a, why) for n, a, why in v}
                for k, v in native_port.lists(entries(), title, report, unread).items()}
    a = names('a')
    assert set(a['work_branch']) == {'floor'} and set(a['not_to_bind']) == {'get', 'mix'}, a
    assert 'before its last change (0.1.25, FloorBits)' in a['work_branch']['floor'][1]
    cull = next(e for e in entries() if e['native'] == 'cull')
    assert native_port.place(cull, 'a', report) == (None, 'db/xdk.json has it at 0x82000030, the recogniser at 0x82000060')
    assert a['bind_now']['cull'][0] == '0x82000030', 'the address of a proof made in the title settles it'
    new = names('new')
    assert new['bind_now'] == {'cull': ('0x82000060', 'proven in a; still to prove here; found by the recogniser (exact)')}, new
    assert '0x82000070' in new['not_to_bind']['floor'][1]
    assert 'the layout lacks mode_control: it may decline' in names('new', ['mode_control', 'zero_float'])['bind_now']['cull'][1]
    named, seen = {'cull': ['0x82000030', '0x82000090']}, {'cull': {'state': 'ambiguous'}}
    for verdict in ('similar', 'differs', 'none'):
        rows = native_port.lists(entries(), 'a', {'cull': {'state': verdict}}, (), named)
        assert [a for _, a, _ in rows['bind_now']] == ['0x82000030'], 'db/libs does not overrule the recogniser'
        assert any(a == '0x82000090' and 'the recogniser says' in why for _, a, why in rows['not_to_bind']), rows
    two = native_port.lists(entries(), 'a', seen, (), named)['bind_now']
    assert [(a, why.split('; ')[0].split(' (')[0]) for n, a, why in two] == [
        ('0x82000030', 'proven here'), ('0x82000090', 'proven in a at another address')], two
    assert 'the layout lacks mode_control[3]: it declines if' in names('new', ['mode_control[3]'])['bind_now']['cull'][1]
    assert 'lacks' not in native_port.lists(entries(), 'a', {}, ['mode_control'])['bind_now'][0][2], 'proven here with it'
    report.pop('cull')
    assert names('a')['bind_now']['cull'][1].startswith('proven here (verify: 5 calls')
    rows = native_port.lists(entries(), 'a', report)
    assert f'ANY360_XDK_BIND(82000030, D3dState<{SPACE}CullMode>)' in native_port.inc(rows['bind_now'], 'a').splitlines()
    text = native_port.inc([(next(e for e in entries() if e['native'] == 'mix'), '0x82000050', 'x')], 'a')
    assert '// ANY360_XDK_BIND_XAUDIO_MIX(82000050, <lock>' in text and 'tools/x.py a' in text, text


def test_repository():
    found = nc.problems(nc.load(nc.DB / 'xdk.json'), nc.load(nc.BINDINGS), nc.code_kinds())
    assert not found, '\n'.join(found)
    data, text = nc.generate()
    for path, now in ((nc.NATIVES, data), (nc.PAGE, text)):
        assert path.read_text(encoding='utf-8') == now, f'{path.name} is out of date: python -I tools/native_catalogue.py'
    natives = json.loads(data)['natives']
    rows = [r for r in nc.load(nc.DB / 'xdk.json') if r['any360'] in ('native', 'title_code')]
    assert len(natives) == len(rows)
    reads = {n['native']: n.get('layout', []) for n in natives}
    assert 'command_limit' in reads['D3DDevice_GpuBeginShaderConstantF4'], 'a field a native declines without is not seen'
    versions = nc.load(nc.VERSIONS)['natives']
    assert set(versions) <= {n['native'] for n in natives}, 'db/native_versions.json is out of date: python -I tools/native_catalogue.py'


def main():
    tests = [f for name, f in sorted(globals().items()) if name.startswith('test_')]
    for t in tests:
        t()
    print(f'native_catalogue: {len(tests)} tests passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
