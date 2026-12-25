#!/usr/bin/env python3
"""The check of a title's XAudio bindings (layer/host/rexglue/cmake/xaudio_vmaddfp_check.cmake) in a build: the project
layer/host/rexglue/tests/xaudio_vmaddfp_check, with sources and generated code written here, configured once and built
after each change:
  - bindings that agree: the build passes, and the next one does not check again;
  - the generated code written in the other form: the build stops, naming the function, both forms and the line to use,
    and stops again when nothing changed; the line used: it passes;
  - the same in a module's source and generated folder; no binding left: it passes;
  - a D3D_TextureLevelBytes bound whose code is of no form read (tools/d3d_level_bytes.py): the build stops; unbound:
    it passes.
A target whose generated folder does not exist passes throughout.

  python -I tools/test_xaudio_check_build.py <cmake> <ninja> <work folder>
"""
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MULTIPLY = 'simde_mm_mul_ps(simde_mm_load_ps(ctx.v1.f32), simde_mm_load_ps(ctx.v2.f32))'
STATEMENTS = {
    'kSplit': 'simde_mm_store_ps(ctx.v0.f32, simde_mm_add_ps(%s, simde_mm_load_ps(ctx.v3.f32)));' % MULTIPLY,
    'kFused': 'simde_mm_store_ps(ctx.v0.f32, rex::ppc::simde_mm_vmaddfp(simde_mm_load_ps(ctx.v1.f32), '
              'simde_mm_load_ps(ctx.v2.f32), simde_mm_load_ps(ctx.v3.f32)));'}

failures = 0


def check(condition, what):
    global failures
    if not condition:
        failures += 1
        print('FAIL:', what)


def body(address, form):
    return 'DEFINE_REX_FUNC(sub_%s) {\n\t// vmaddfp v0,v1,v2,v3\n\t%s\n}\n' % (address, STATEMENTS[form])


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    cmake, ninja, work = argv[0], argv[1], Path(argv[2])
    if work.exists():
        shutil.rmtree(work)
    title, build = work / 'title', work / 'build'
    stamp = [time.time()]

    def write(name, text):
        path = title / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')
        if build.exists():
            stamp[0] = max(stamp[0] + 2, time.time() + 2)  # newer than what the last build wrote
            os.utime(str(path), (stamp[0], stamp[0]))

    def run(*args):
        r = subprocess.run(list(args), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
        return r.returncode, r.stdout

    def built():
        return run(cmake, '--build', str(build))

    def stops(what, *words):
        code, out = built()
        check(code != 0 and all(w in out for w in words), '%s: exit %d, %s' % (what, code, out[-900:]))

    def passes(what):
        code, out = built()
        check(code == 0, '%s: exit %d, %s' % (what, code, out[-900:]))
        return out

    write('generated/default/t_recomp.0.cpp', body('82000000', 'kSplit'))
    write('generated/module/m_recomp.0.cpp', body('88000000', 'kFused'))
    write('natives.cpp', 'ANY360_XDK_BIND_XAUDIO_MIX(82000000, 0x82000010, 0x82000020, kSplit)\n')
    write('module_natives.cpp', 'ANY360_XDK_BIND_XAUDIO_I3DL2(88000000, kA, kFused)\n')
    code, out = run(cmake, '-S', str(ROOT / 'layer' / 'host' / 'rexglue' / 'tests' / 'xaudio_vmaddfp_check'), '-B',
                    str(build), '-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM=' + ninja, '-DTITLE=' + title.resolve().as_posix(),
                    '-DPython3_EXECUTABLE=' + sys.executable)
    check(code == 0, 'configure: ' + out[-900:])
    if code:
        return 1
    out = passes('bindings that agree')
    for line in ('title9: 1 vmaddfp form checked', 'title9_module: 1 vmaddfp form checked',
                 'title9_absent: 0 vmaddfp forms checked', 'title9: 0 D3D_TextureLevelBytes forms checked',
                 'title9: 0 DrawVerticesUP forms checked',
                 'title9: 0 D3D bindings on a field its layout leaves unread'):
        check(line in out, '%s: %s' % (line, out[-900:]))
    check('vmaddfp' not in passes('nothing changed'), 'nothing changed: checked again')

    write('generated/default/t_recomp.0.cpp', body('82000000', 'kFused'))
    words = ('natives.cpp:1: error: title9: sub_82000000 is bound kSplit', 'does vmaddfp kFused',
             'ANY360_XDK_BIND_XAUDIO_MIX(82000000, 0x82000010, 0x82000020, kFused)')
    stops('regenerated in the other form', *words)
    stops('regenerated in the other form, built again', *words)
    write('natives.cpp', 'ANY360_XDK_BIND_XAUDIO_MIX(82000000, 0x82000010, 0x82000020, kFused)\n')
    passes('the line used')

    write('module_natives.cpp', 'ANY360_XDK_BIND_XAUDIO_I3DL2(88000000, kA, kSplit)\n')
    stops('a module\'s binding edited', 'title9_module: sub_88000000 is bound kSplit',
          'ANY360_XDK_BIND_XAUDIO_I3DL2(88000000, kA, kFused)')
    write('module_natives.cpp', '// no binding\n')
    passes('no binding left')

    code = body('82000000', 'kFused')
    write('generated/default/t_recomp.0.cpp', code + 'DEFINE_REX_FUNC(sub_82000200) {\n\t// li r3,0\n\t// blr\n}\n')
    write('natives.cpp', 'ANY360_XDK_BIND(82000200, D3dState<TextureLevelBytes>)\n')
    stops('level bytes of no form read', 'natives.cpp:1: error: title9: sub_82000200 is bound TextureLevelBytes',
          'leave it unbound')
    write('natives.cpp', '// D3D_TextureLevelBytes 82000200 not bound\n')
    passes('level bytes not bound')
    print('test_xaudio_check_build: %s' % ('FAIL (%d)' % failures if failures else 'ok'))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
