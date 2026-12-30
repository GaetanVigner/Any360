#!/usr/bin/env python3
"""Writes the reference models of the titles' own shader flush (their recompiled code, through tools/ppc_model.py) for
host_d3d_flush_shaders_tests: a flush, a copy and a link model a module on this machine that has the build and whose
image is here too (titles/<title>/pipeline.json's `generated` and `image`), and d3d_flush_shaders_models.h listing them
with what tools/d3d_flush_shaders.py read of each. Nothing of a title is kept in the repository: the headers go to the
build folder.

Usage: d3d_flush_shaders_models.py <out folder> [<title> ...]   (no title: every title with a D3D layout)
Standard library only, Python 3.8.
"""
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_draw_helpers  # noqa: E402
import d3d_flush_shaders as flush  # noqa: E402
from d3d_texture_models import folders  # noqa: E402
from own_code_checks import pe_base  # noqa: E402


def images_of(title, modules):
    """[(path, base, size)] of the title's images here: the configured one, <module>_image.bin beside it for the others."""
    pipeline = json.loads((ROOT / 'titles' / title / 'pipeline.json').read_text(encoding='utf-8'))
    if not pipeline.get('image'):
        return []
    path = Path(pipeline['image'])
    out = [(path, int(pipeline['image_base'], 16))]
    out += [(p, pe_base(p)) for p in (path.parent / (m + '_image.bin') for m in modules) if p != path and p.exists()]
    return [(p, base, p.stat().st_size) for p, base in out if p.exists() and base]


# The functions the flush is made of: (its build's name or its place in the link's calls, Any360's native of it).
PIECES = (('control', 'D3D_UpdateShaderControl'), ('list', 'D3D_LoadShaderLiterals'), ('cache', 'D3D_PatchedShaderCache'),
          ('patch', 'D3D_PatchVertexFetches'), ('copy', 'D3D_CopyPatchedShader'), ('link', 'D3D_LinkShaders'),
          (0, 'D3D_EmptyShaderExports'), (1, 'D3D_RemapShaderExports'))


def calls_of(asm):
    return [int(m.group(1), 16) for m in map(flush.CALL.match, asm[2:]) if m]


def main():
    out = Path(sys.argv[1])
    titles = sys.argv[2:] or ['crackdown'] + sorted(p.parent.name for p in (ROOT / 'titles').glob('*/d3d_layout.json'))
    out.mkdir(parents=True, exist_ok=True)
    rows, includes, here = [], [], []
    for title in titles:
        found, images = folders(title), []
        if found:
            images = images_of(title, [g.name for g in found])
            values = d3d_draw_helpers.values_of(title)
        for generated in found if images else ():
            bodies = d3d_draw_helpers.title_bodies(title, generated.name)
            build, refused = flush.recognise(bodies, values)
            for address, reason in refused:
                print('d3d_flush_shaders_models: %s %s sub_%08X left out: %s' % (title, generated.name, address, reason))
            if not build:
                continue
            path, base = next(((p, b) for p, b, size in images if all(
                b <= a < b + size - 64 for a in (build['function'], build['swizzles'], build['sizes']))), (None, 0))
            if not path:
                print('d3d_flush_shaders_models: %s %s left out: no image of the module' % (title, generated.name))
                continue
            here.append(title)
            functions = {int(n[-8:], 16): a for n, a in bodies.items()}
            slots = calls_of(functions[build['copy']])
            reserve, room = slots[0], calls_of(functions[build['list']])[0]
            outside = [room] + [a for a in calls_of(functions.get(reserve, [])) if a != room]
            if build['tail']:
                outside.append(calls_of(functions[build['function']])[1])
            name = '%s_%s' % (title, generated.name)
            linked = [a for a in calls_of(functions[build['link']])]
            pieces = [(native, linked[of] if isinstance(of, int) else build[of]) for of, native in PIECES]
            parts = [('flush', build['function']), ('whole', build['function'])] + [('%08X' % a, a) for _, a in pieces]
            for part, root in parts:
                others = [a for _, a in pieces if a != root and part != 'whole']
                command = [sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py')]
                for a in sorted(set(outside + others)):
                    command += ['--external', '%08X' % a]
                header = 'd3d_flush_shaders_%s_%s.h' % (name, part)
                subprocess.run(command + [str(generated), 'd3d_flush_%s_%s' % (name, part), str(out / header),
                                          '%08X' % root], check=True)
                includes.append('#include "%s"' % header)
            tests_byte = any(re.match(r'lbz r\d+,8\(r\d+\)$', s) for s in functions[build['copy']])
            space = '&any360::xdk::reference::d3d_flush_%s_' % name
            form = 'any360::host::rexglue::d3d_draw::FlushShaders<any360::host::rexglue::d3d_draw::detail::FlushForm{%s}>'
            tail = 'true' if build['tail'] else 'false'
            right, wrong = '%s, %d, %d' % (tail, build['hold'], build['hold_state']), []
            if build['tail']:
                wrong.append(('hold', 'true, %d, %d' % (build['hold'] + 64, build['hold_state'])))
                wrong.append(('hold_state', 'true, %d, %d' % (build['hold'], build['hold_state'] + 64 if build['hold_state']
                                                          else build['hold'] + 8)))
            wrong += [(None, right)] * (2 - len(wrong))
            case = 'any360::host::rexglue::d3d::state::ShaderHelper<%s, any360::host::rexglue::d3d_draw::detail::FlushForm{%s}>'
            cases = ', '.join('{&%s::Setup, &%s::Native, &%s::Normalize}' % ((case % (records, right),) * 3)
                              for records in ('false', 'true'))
            listed = ',\n      '.join('{"%s", 0x%08Xu, %s%08X::sub_%08X}' % (native, a, space, a, a) for native, a in pieces)
            rows.append('    {"%s", "%s", "%s", 0x%08Xu, 0x%08Xu, 0x%08Xu, 0x%08Xu,\n'
                        '     %sflush::sub_%08X, %swhole::sub_%08X,\n     {%s},\n'
                        '     %du, %s, %s, %du, %du, 0x%08Xu, 0x%08Xu,\n     &%s,\n     {%s},\n     {%s}},' % (
                            title, generated.name, path.as_posix(), base, build['function'], build['copy'], build['link'],
                            space, build['function'], space, build['function'], listed,
                            build['link_first'], 'true' if tests_byte else 'false', tail, build['hold'],
                            build['hold_state'], build['swizzles'], build['sizes'], form % right,
                            cases, ',\n      '.join('{%s, &%s}' % ('"%s"' % n if n else 'nullptr', form % f) for n, f in wrong)))
    lines = ['// Generated by tools/d3d_flush_shaders_models.py: the titles\' shader flush as their recompiled code runs it',
             '// (any360/xdk/ppc_model.h). Do not edit.', '#pragma once', ''] + includes + [
        '', 'using D3dFlushNative = bool (*)(PPCContext&, uint8_t*, const any360::xdk::Memory&, bool);',
        'using D3dFlushModelCall = void (*)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);',
        'struct D3dFlushShadersModel {',
        '  const char* title;', '  const char* module;', '  const char* image;',
        '  uint32_t image_base, function, copy_function, link_function;',
        '  D3dFlushModelCall flush, whole;  // whole: the pieces called straight, for the bench', '  struct Piece {  // a function the flush is made of',
        '    const char* native;', '    uint32_t function;', '    D3dFlushModelCall run;', '  } pieces[8];',
        '  uint32_t link_first;', '  bool copy_tests_byte;  // the copy, not the link, tests byte 8 of the part',
        '  bool tail;', '  uint32_t hold, hold_state, swizzles, sizes;', '  D3dFlushNative native;',
        '  struct Case {  // the in-port self-test\'s, as PM4 and as records',
        '    void (*setup)(any360::host::rexglue::d3d::CallSetup&, PPCContext&);',
        '    bool (*native)(PPCContext&, uint8_t*);',
        '    void (*normalize)(any360::host::rexglue::d3d::CallSetup&, PPCContext&);', '  } cases[2];',
        '  struct Wrong {', '    const char* what;', '    D3dFlushNative native;', '  } wrong[2];', '};',
        'inline const D3dFlushShadersModel kD3dFlushShadersModels[] = {'] + rows + ['    {},', '};']
    text = '\n'.join(lines) + '\n'
    target = out / 'd3d_flush_shaders_models.h'
    if not target.exists() or target.read_text(encoding='utf-8') != text:
        target.write_text(text, encoding='utf-8')
    print('d3d_flush_shaders_models: %d functions (%s)' % (len(rows), ', '.join(here)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
