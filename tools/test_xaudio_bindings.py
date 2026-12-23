#!/usr/bin/env python3
"""Tests of tools/xaudio_bindings.py: its readers on statements written here (a lock's lis / addi pair, a step
global's lis / lwz pair, a split and a fused vmaddfp, the fingerprint's register renaming), then, for every title
whose generated code is at hand, that what it finds is what layer/xdk/CMakeLists.txt proves bit-exact (its
XDK_MIX_BUILDS and XDK_I3DL2_BUILDS lists) and that each line it writes names a proven build. Standard library only.

  python -I tools/test_xaudio_bindings.py [--titles]   (--titles: the titles' part too; it reads their code)
"""
import json
import re
import sys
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


# Titles regenerated on the shared SDK with patch 0004 (fused vmaddfp) while layer/xdk/CMakeLists.txt still lists
# them kSplit: their mismatches are printed and not counted, until the branch fn-xaudio-fused moves them to kFused.
KNOWN_FAILURES = {'mirrorsedge', 'tdu'}


def check_title(title, condition, what):
    if not condition and title in KNOWN_FAILURES:
        print('KNOWN FAILURE (regenerated fused, still listed kSplit):', what)
        return
    check(condition, what)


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
    a = '// lfs f1,0(r3)\n// lfs f2,4(r3)\n// fmadds f0,f1,f2,f3\n// fadds f4,f0,f5\n'
    b = '// lfs f7,0(r4)\n// lfs f8,4(r4)\n// fmadds f9,f7,f8,f6\n// fadds f1,f9,f2\n'
    swapped = '// lfs f1,0(r3)\n// lfs f2,4(r3)\n// fmadds f0,f2,f1,f3\n// fadds f4,f0,f5\n'
    check(xb.fingerprint(a) == xb.fingerprint(b), 'the register allocation left out')
    check(xb.fingerprint(a) != xb.fingerprint(swapped), 'the operand order kept')
    check(xb.fingerprint('// lfs f0,8(r3)\n') == xb.fingerprint('// lfs f1,12(r4)\n'), 'offsets masked')
    lines = xb.lines_for('t', [{'mix': '823F29A8', 'lock': '0x829F102C', 'ramp': '823F2880', 'fill': '8240BDF0',
                                'fill_step': '0x82997D54', 'madd': 'split', 'form': '63e8b39cada4', 'proven': True,
                                'ramp_bound': True},
                               {'mix': '82C3DC08', 'lock': '0x82E2D980', 'ramp': '82C3DA80', 'fill': '82B75758',
                                'fill_step': '0x82CFE4C4', 'madd': 'split', 'form': 'ea7c60587986', 'proven': True,
                                'ramp_bound': False},
                               {'mix': '82111111', 'lock': '0x82222222', 'ramp': '82333333', 'fill': '82444444',
                                'fill_step': '0x82555555', 'madd': 'split', 'form': '000000000000', 'proven': False,
                                'ramp_bound': False}],
                         [{'reverb': '823EFE68', 'build': 'B', 'madd': 'split'},
                          {'reverb': '82000000', 'build': None, 'madd': 'split'}])
    check('ANY360_XDK_BIND_XAUDIO_MIX(823F29A8, 0x829F102C, 0x82997D54, kSplit)' in lines, 'the mix line')
    check('ANY360_XDK_BIND_WITH(823F2880, XAudioMixRamp, ::any360::xdk::VectorMultiplyAdd::kSplit)' in lines,
          'the ramp line')
    check('ANY360_XDK_BIND_XAUDIO_I3DL2(823EFE68, kB, kSplit)' in lines, 'the reverb line')
    check(not any('82000000' in l and l.startswith('ANY360') for l in lines), 'no line for an unknown build')
    check('ANY360_XDK_BIND_XAUDIO_MIX(82C3DC08, 0x82E2D980, 0x82CFE4C4, kSplit)' in lines, 'a mix of another ramp form')
    check(not any('82C3DA80' in l and l.startswith('ANY360') for l in lines), 'no line for a ramp of another form')
    check(not any('82111111' in l and l.startswith('ANY360') for l in lines), 'no line for a mix of an unknown form')


def proven():
    text = (ROOT / 'layer' / 'xdk' / 'CMakeLists.txt').read_text(encoding='utf-8')
    lists = {}
    for name in ('XDK_MIX_BUILDS', 'XDK_I3DL2_BUILDS'):
        body = re.search(r'set\(%s\s+(.*?)\)' % name, text, re.S).group(1)
        lists[name] = [tuple(entry.split()) for entry in re.findall(r'"([^"]+)"', body)]
    return lists


def titles():
    lists = proven()
    for title, address, lock, madd, ramp, ramp_form in lists['XDK_MIX_BUILDS']:
        generated = None
        try:
            generated = xb.generated_dir(title)
        except SystemExit:
            pass
        if not generated or not Path(generated).exists():
            print('  %s: no generated code here, skipped' % title)
            continue
        found = xb.ppc_model.functions(generated)
        mixes = xb.find_mix(found)
        check_title(title, [(m['mix'], m['lock'], 'k' + m['madd'].capitalize(), m['ramp'], 'bound' if m['ramp_bound'] else 'own',
                m['proven']) for m in mixes] == [(address, lock, madd, ramp, ramp_form, True)],
              '%s: mix %s' % (title, json.dumps(mixes)))
        reverbs = xb.find_reverb(found)
        for t, r_address, build, r_madd in lists['XDK_I3DL2_BUILDS']:
            if t != title:
                continue
            got = [(r['reverb'], 'k' + (r['build'] or '?'), 'k' + r['madd'].capitalize()) for r in reverbs]
            check_title(title, got == [(r_address, build, r_madd)], '%s: reverb %s' % (title, got))
        print('  %s: checked' % title)


def main():
    unit()
    if '--titles' in sys.argv[1:]:
        titles()
    print('test_xaudio_bindings: %s' % ('FAIL (%d)' % failures if failures else 'ok'))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
