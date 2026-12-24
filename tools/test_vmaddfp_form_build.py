#!/usr/bin/env python3
"""The vmaddfp form a build test takes from a title's generated code (layer/xdk/cmake/xaudio_vmaddfp_form.cmake), built
for real: a stand-in generated folder holds a copy of a title's generated mix ramp (Fable II's 82CD8E38, SvR 2009's
82760860, whichever form each is generated in now, the missing form written from the other; renamed sub_82000000), and
the project layer/xdk/tests/vmaddfp_form is configured once, then built after each change of the folder, never configured
again by hand:
  - the split copy: kSplit; the fused copy written over it (a regeneration): kFused at the next build; the function
    moved to a new file (a regeneration that adds one): still read;
  - a body with both forms, one with no vmaddfp, one whose vmaddfp is neither form: the build fails, naming the title.
The titles' generated folders are only read.

  python -I tools/test_vmaddfp_form_build.py <cmake> <ninja> <work folder>
Exits 77 (skipped) when neither title's generated code is here.
"""
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import xaudio_bindings as xb  # noqa: E402

failures = 0


def check(condition, what):
    global failures
    if not condition:
        failures += 1
        print('FAIL:', what)


def copy_of(title, address):
    """The title's generated body of sub_<address>, renamed sub_82000000; None when its code is not here."""
    try:
        generated = xb.generated_dirs(title)[0]
    except SystemExit:
        return None
    if not Path(generated).exists():
        return None
    found = xb.ppc_model.functions(generated)
    if address not in found:
        return None
    return found[address].replace('sub_' + address, 'sub_82000000')


def split_of(fused):
    return re.sub(r'rex::ppc::simde_mm_vmaddfp\(([^;]*)\)\);',
                  lambda m: 'simde_mm_add_ps(simde_mm_mul_ps(%s), %s));' % tuple(m.group(1).rsplit(', ', 1)), fused)


def both_forms(bodies):
    """(split, fused): the bodies of each form, the missing one written from the other."""
    of = {xb.madd_of(body): body for body in bodies}
    split, fused = of.get('split'), of.get('fused')
    if not split:
        split = split_of(fused)
    if not fused:
        fused = split.replace('simde_mm_add_ps(simde_mm_mul_ps(', 'rex::ppc::simde_mm_vmaddfp((')
    return split, fused


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    cmake, ninja, work = argv[0], argv[1], Path(argv[2])
    fused, split = copy_of('fable2', '82CD8E38'), copy_of('svr2009', '82760860')
    if not fused and not split:
        print('test_vmaddfp_form_build: no generated code of Fable II or SvR 2009 here, skipped')
        return 77
    split, fused = both_forms([body for body in (split, fused) if body])
    check(xb.madd_of(fused) == 'fused' and xb.madd_of(split) == 'split', 'the two copies\' forms')
    if work.exists():
        shutil.rmtree(work)
    generated, build = work / 'generated', work / 'build'
    generated.mkdir(parents=True)
    header = build / 'vmaddfp_form.h'
    stamp = [time.time()]

    def write(name, body, remove=()):
        for r in remove:
            (generated / r).unlink()
        path = generated / name
        path.write_text('#include "t_init.h"\n\n' + body, encoding='utf-8')
        stamp[0] = max(stamp[0] + 2, time.time() + 2)  # newer than the header the last build wrote
        os.utime(path, (stamp[0], stamp[0]))

    def run(*args):
        r = subprocess.run(list(args), capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr

    def form():
        return header.read_text(encoding='utf-8').strip().splitlines()[-1] if header.exists() else ''

    write('t_recomp.0.cpp', split)
    code, out = run(cmake, '-S', str(ROOT / 'layer' / 'xdk' / 'tests' / 'vmaddfp_form'), '-B', str(build), '-G',
                    'Ninja', '-DCMAKE_MAKE_PROGRAM=' + ninja, '-DGENERATED=' + generated.as_posix(),
                    '-DPython3_EXECUTABLE=' + sys.executable)
    check(code == 0, 'configure: ' + out[-800:])
    if code:
        return 1
    build_cmd = (cmake, '--build', str(build))
    code, out = run(*build_cmd)
    check(code == 0 and form() == '#define XDK_TEST_MADD kSplit', 'the split copy: %s %s' % (form(), out[-400:]))

    write('t_recomp.0.cpp', fused)
    code, out = run(*build_cmd)
    check(code == 0 and form() == '#define XDK_TEST_MADD kFused', 'the fused copy over it: %s %s' % (form(), out[-400:]))
    check('Re-running CMake' not in out, 'the fused copy over it: no configure')

    write('t_recomp.1.cpp', split, remove=['t_recomp.0.cpp'])
    code, out = run(*build_cmd)
    check(code == 0 and form() == '#define XDK_TEST_MADD kSplit', 'moved to a new file: %s %s' % (form(), out[-400:]))

    both = split.replace('\n}', '\n' + '\n'.join(fused.splitlines()[1:-1]) + '\n}', 1)
    no_vmaddfp = re.sub(r'\t// vmaddfp[^\n]*\n', '', fused)
    neither = re.sub(r'rex::ppc::simde_mm_vmaddfp\(', 'other_operation(', fused)
    for body, words in ((both, 'has fused and split vmaddfp both'), (no_vmaddfp, 'has no vmaddfp'),
                        (neither, 'has a vmaddfp neither fused nor split')):
        write('t_recomp.1.cpp', body)
        code, out = run(*build_cmd)
        check(code != 0 and 'title9: sub_82000000 ' + words in out, '%s: exit %d, %s' % (words, code, out[-600:]))

    write('t_recomp.1.cpp', fused)
    code, out = run(*build_cmd)
    check(code == 0 and form() == '#define XDK_TEST_MADD kFused', 'fixed again: %s %s' % (form(), out[-400:]))
    print('test_vmaddfp_form_build: %s' % ('FAIL (%d)' % failures if failures else 'ok'))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
