#!/usr/bin/env python3
"""Tests of tools/xaudio_bindings.py: its readers on statements written here (a lock's lis / addi pair, a step
global's lis / lwz pair, a split and a fused vmaddfp, the fingerprint's register renaming), the check of a title's
bindings (--check-binds) and a title of several modules on folders written here, then, for every title
whose generated code is at hand, that what it finds is what layer/xdk/CMakeLists.txt proves bit-exact (its
XDK_MIX_BUILDS, XDK_I3DL2_BUILDS and XDK_EFFECT_BUILDS lists: addresses, lock, ramp, ramp form and reverb build; the
vmaddfp form is read at build time, --vmaddfp-form) and that each line it writes names a proven build. Standard library
only.

  python -I tools/test_xaudio_bindings.py [--titles]   (--titles: the titles' part too; it reads their code)
"""
import json
import re
import sys
import tempfile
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


MIX = """DEFINE_REX_FUNC(sub_82000000) {
\t// bl 0x8294ea58
\t__imp__KeRaiseIrqlToDpcLevel(ctx, base);
\t// lis r11,-32097
\tctx.r11.s64 = -2103508992;
\t// addi r26,r11,4140
\tctx.r26.s64 = ctx.r11.s64 + 4140;
\t// vmaddfp v0,v0,v12,v13
\tctx.fpscr.enableFlushModeUnconditional();
\tsimde_mm_store_ps(ctx.v0.f32, simde_mm_add_ps(simde_mm_mul_ps(simde_mm_load_ps(ctx.v0.f32), simde_mm_load_ps(ctx.v12.f32)), simde_mm_load_ps(ctx.v13.f32)));
}
"""
FUSED = """\t// vmaddfp v0,v0,v12,v13
\tctx.fpscr.enableFlushModeUnconditional();
\tsimde_mm_store_ps(ctx.v0.f32, rex::ppc::simde_mm_vmaddfp(simde_mm_load_ps(ctx.v0.f32), simde_mm_load_ps(ctx.v12.f32), simde_mm_load_ps(ctx.v13.f32)));
"""
FILL = """\t// lis r10,-32103
\tctx.r10.s64 = -2103902208;
\t// lwz r6,32084(r10)
\tctx.r6.u64 = REX_LOAD_U32(ctx.r10.u32 + 32084);
"""


def unit():
    check(xb.pair_after(MIX, '__imp__KeRaiseIrqlToDpcLevel', xb.ADDI) == 0x829F102C, 'lock from lis / addi')
    check(xb.pair_after('DEFINE\n' + FILL, 'DEFINE', xb.LWZ) == 0x82997D54, 'step global from lis / lwz')
    check(xb.madd_of(MIX) == 'split', 'a split vmaddfp')
    check(xb.madd_of(FUSED) == 'fused', 'a fused vmaddfp')
    check(xb.madd_of(MIX + FUSED) is None, 'both forms: none')
    check(xb.madd_of('// vmaddfp v0,v1,v2,v3\n\tctx.v0 = other(ctx.v1);\n') is None, 'neither form: none')
    found = {'82000000': MIX, '82000100': 'DEFINE_REX_FUNC(sub_82000100) {\n' + FUSED + '}\n',
             '82000200': MIX + FUSED, '82000300': 'DEFINE_REX_FUNC(sub_82000300) {\n}\n',
             '82000400': '\t// vmaddfp v0,v1,v2,v3\n\tctx.v0 = other(ctx.v1);\n'}
    check(xb.vmaddfp_form('t', found, ['82000000']) == 'kSplit', 'the split form')
    check(xb.vmaddfp_form('t', found, ['82000100']) == 'kFused', 'the fused form')
    for addresses, words in ((['82000200'], 'fused and split'), (['82000300'], 'no vmaddfp'),
                             (['82000400'], 'neither fused nor split'), (['82000000', '82000100'], 'differ'),
                             (['82FFFFFF'], 'not in its generated code')):
        try:
            xb.vmaddfp_form('title9', found, addresses)
            check(False, '%s: no error' % addresses)
        except ValueError as e:
            check(str(e).startswith('title9: ') and words in str(e), '%s: %s' % (addresses, e))
    a = '// lfs f1,0(r3)\n// lfs f2,4(r3)\n// fmadds f0,f1,f2,f3\n// fadds f4,f0,f5\n'
    b = '// lfs f7,0(r4)\n// lfs f8,4(r4)\n// fmadds f9,f7,f8,f6\n// fadds f1,f9,f2\n'
    swapped = '// lfs f1,0(r3)\n// lfs f2,4(r3)\n// fmadds f0,f2,f1,f3\n// fadds f4,f0,f5\n'
    check(xb.fingerprint(a) == xb.fingerprint(b), 'the register allocation left out')
    check(xb.fingerprint(a) != xb.fingerprint(swapped), 'the operand order kept')
    check(xb.fingerprint('// lfs f0,8(r3)\n') == xb.fingerprint('// lfs f1,12(r4)\n'), 'offsets masked')
    lines = xb.lines_for('t', [{'mix': '823F29A8', 'lock': '0x829F102C', 'ramp': '823F2880', 'fill': '8240BDF0',
                                'fill_step': '0x82997D54', 'madd': 'split', 'form': '63e8b39cada4', 'proven': True,
                                'ramp_bound': 'A'},
                               {'mix': '82C3DC08', 'lock': '0x82E2D980', 'ramp': '82C3DA80', 'fill': '82B75758',
                                'fill_step': '0x82CFE4C4', 'madd': 'split', 'form': 'ea7c60587986', 'proven': True,
                                'ramp_bound': None},
                               {'mix': '82111111', 'lock': '0x82222222', 'ramp': '82333333', 'fill': '82444444',
                                'fill_step': '0x82555555', 'madd': 'split', 'form': '000000000000', 'proven': False,
                                'ramp_bound': None}],
                         [{'reverb': '823EFE68', 'build': 'B', 'madd': 'split'},
                          {'reverb': '82000000', 'build': None, 'madd': 'split'}])
    check('ANY360_XDK_BIND_XAUDIO_MIX(823F29A8, 0x829F102C, 0x82997D54, kSplit)' in lines, 'the mix line')
    check('ANY360_XDK_BIND_XAUDIO_MIX_RAMP(823F2880, kA, kSplit)' in lines, 'the ramp line')
    check('ANY360_XDK_BIND_XAUDIO_I3DL2(823EFE68, kB, kSplit)' in lines, 'the reverb line')
    check(not any('82000000' in l and l.startswith('ANY360') for l in lines), 'no line for an unknown build')
    check('ANY360_XDK_BIND_XAUDIO_MIX(82C3DC08, 0x82E2D980, 0x82CFE4C4, kSplit)' in lines, 'a mix of another ramp form')
    check(not any('82C3DA80' in l and l.startswith('ANY360') for l in lines), 'no line for a ramp of another form')
    check(not any('82111111' in l and l.startswith('ANY360') for l in lines), 'no line for a mix of an unknown form')


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8')
    return path


def binds():
    """--check-binds on sources and generated folders written here."""
    function = 'DEFINE_REX_FUNC(sub_%s) {\n%s}\n'
    split = MIX.split('\n', 1)[1].rsplit('}', 1)[0]
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        generated, module, absent = root / 'generated' / 'default', root / 'generated' / 'module', root / 'absent'
        write(generated / 't_recomp.0.cpp', function % ('82000000', split) + function % ('82000100', '\treturn;\n'))
        write(generated / 't_recomp.1.cpp', function % ('82000200', FUSED) + function % ('82000300', split + FUSED))
        write(module / 'm_recomp.0.cpp', function % ('82000000', FUSED))

        def checked(text, where=generated):
            return xb.check_binds('title9', str(where), [write(root / 'src' / 'natives.cpp', text)])

        agree = ('ANY360_XDK_BIND_XAUDIO_MIX(82000000, 0x829F102C, 0x82997D54, kSplit)\n'
                 'ANY360_XDK_BIND_XAUDIO_MIX_RAMP(82000200, kA, kFused)\n'
                 'ANY360_XDK_BIND_XAUDIO_I3DL2(82000200,\n    kB, kFused)  // kSplit\n')
        check(checked(agree) == ([], [], 3), 'bindings that agree: %s' % (checked(agree),))
        for line, right in (('ANY360_XDK_BIND_XAUDIO_MIX(82000000, 0x829F102C, 0x82997D54, kFused)', 'kSplit'),
                            ('ANY360_XDK_BIND_XAUDIO_MIX_RAMP(82000200, kA, kSplit)', 'kFused'),
                            ('ANY360_XDK_BIND_XAUDIO_I3DL2(82000200, kB, kSplit)', 'kFused')):
            errors, notes, _ = checked('\n' + line + '\n')
            wrong = 'kSplit' if right == 'kFused' else 'kFused'
            check(len(errors) == 1 and not notes and all(w in errors[0] for w in (
                'natives.cpp:2: error: title9: sub_82000', 'is bound ' + wrong, 'does vmaddfp ' + right,
                '\n  ' + line.replace(wrong, right))), 'a binding that disagrees: %s' % errors)
        for address in ('82000100', '82000300'):
            errors = checked('ANY360_XDK_BIND_XAUDIO_I3DL2(%s, kB, kSplit)\n' % address)[0]
            check(len(errors) == 1 and 'sub_%s has' % address in errors[0], 'no one form: %s' % errors)
        errors, notes, count = checked('ANY360_XDK_BIND_XAUDIO_I3DL2(82FFFFFF, kB, kSplit)\n')
        check(not errors and count == 0 and 'sub_82FFFFFF is not in' in notes[0], 'a function of another folder')
        for text in ('', '// ANY360_XDK_BIND_XAUDIO_I3DL2(82000000, kB, kFused)\n',
                     '/*\nANY360_XDK_BIND_XAUDIO_I3DL2(82000000, kB, kFused)\n*/\n',
                     '#define BIND \\\n  ANY360_XDK_BIND_XAUDIO_I3DL2(82000000, kB, kFused)\n',
                     'ANY360_XDK_BIND_XAUDIO_I3DL2_PROCESS(82000000, 0x83337070, 82000200)\n'
                     'ANY360_XDK_BIND_XAUDIO_XMA_SUBMIT(82000000, kNone)\n'):
            check(checked(text) == ([], [], 0), 'no binding: %r' % text)
        after_string = 'auto p = "shaders/*";\nANY360_XDK_BIND_XAUDIO_I3DL2(82000000, kB, kFused)\n/* */\n'
        check(len(checked(after_string)[0]) == 1, 'a binding after a string holding /*')
        one = 'ANY360_XDK_BIND_XAUDIO_MIX(82000000, 0x829F102C, 0x82997D54, kSplit)\n'
        check(checked(one, absent) == ([], [], 0), 'no generated code')
        check(checked(one)[0] == [] and len(checked(one, module)[0]) == 1, 'each module against its own folder')


def modules():
    """A title whose "generated" is a list, and what is written for it."""
    root = xb.ROOT
    try:
        with tempfile.TemporaryDirectory() as folder:
            xb.ROOT = Path(folder)
            write(xb.ROOT / 'titles' / 'one' / 'pipeline.json', '{"generated": "a/default"}')
            write(xb.ROOT / 'titles' / 'two' / 'progress.json', '{"generated": ["a/default", "a/game"]}')
            check(xb.generated_dirs('one') == ['a/default'], 'one folder')
            check(xb.generated_dirs('two') == ['a/default', 'a/game'], 'two folders')
    finally:
        xb.ROOT = root
    reverb = {'reverb': '823EFE68', 'build': 'B', 'madd': 'split'}
    parts = [('a/default', 0, [], []), ('a/game', 9, [], [reverb])]
    lines = xb.render('two', parts, False).splitlines()
    check(lines[:3] == ['// Module default (a/default):', '// No generated code here.', '// Module game (a/game):'] and
          'ANY360_XDK_BIND_XAUDIO_I3DL2(823EFE68, kB, kSplit)' in lines[3:], 'each module\'s lines: %s' % lines)
    check(json.loads(xb.render('two', parts, True))['modules'][1] ==
          {'generated': 'a/game', 'mix': [], 'i3dl2': [reverb]}, 'each module\'s JSON')
    check(json.loads(xb.render('one', parts[1:], True)) == {'title': 'one', 'mix': [], 'i3dl2': [reverb]} and
          xb.render('one', parts[1:], False) == '\n'.join(xb.lines_for('one', [], [reverb])), 'one module: as before')


def proven():
    text = (ROOT / 'layer' / 'xdk' / 'CMakeLists.txt').read_text(encoding='utf-8')
    lists = {}
    for name in ('XDK_MIX_BUILDS', 'XDK_I3DL2_BUILDS', 'XDK_EFFECT_BUILDS'):
        body = re.search(r'set\(%s\s+(.*?)\)' % name, text, re.S).group(1)
        lists[name] = [tuple(entry.split()) for entry in re.findall(r'"([^"]+)"', body)]
    return lists


def titles():
    lists = proven()
    for title, address, lock, ramp, ramp_form in lists['XDK_MIX_BUILDS']:
        generated = None
        try:
            generated = xb.generated_dirs(title)[0]
        except SystemExit:
            pass
        if not generated or not Path(generated).exists():
            print('  %s: no generated code here, skipped' % title)
            continue
        found = xb.ppc_model.functions(generated)
        mixes = xb.find_mix(found)
        check([(m['mix'], m['lock'], m['ramp'], 'k' + m['ramp_bound'] if m['ramp_bound'] else 'own', m['proven'])
               for m in mixes] == [(address, lock, ramp, ramp_form, True)], '%s: mix %s' % (title, json.dumps(mixes)))
        check(all(m['madd'] in ('split', 'fused') for m in mixes), '%s: the mix\'s vmaddfp form' % title)
        reverbs = xb.find_reverb(found)
        for t, r_address, build in lists['XDK_I3DL2_BUILDS']:
            if t != title:
                continue
            got = [(r['reverb'], 'k' + (r['build'] or '?')) for r in reverbs]
            check(got == [(r_address, build)], '%s: reverb %s' % (title, got))
            check(all(r['madd'] in ('split', 'fused') for r in reverbs), '%s: the reverb\'s vmaddfp form' % title)
            # The process's row names the same reverb and build.
            for e_title, e_address, e_lock, e_reverb, e_build in lists['XDK_EFFECT_BUILDS']:
                if e_title == title:
                    check((e_reverb, e_build) == (r_address, build), '%s: the process\'s reverb %s %s'
                          % (title, e_reverb, e_build))
        print('  %s: checked' % title)


def main():
    unit()
    binds()
    modules()
    if '--titles' in sys.argv[1:]:
        titles()
    print('test_xaudio_bindings: %s' % ('FAIL (%d)' % failures if failures else 'ok'))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
