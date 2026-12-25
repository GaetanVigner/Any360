#!/usr/bin/env python3
"""tools/inventory.py over a title made of several code modules: "generated" as one folder or a list of folders (an
executable plus its XEX DLLs, each recompiled into its own folder), on made-up generated code. Exits 1 on a failure.

  python -I tools/test_inventory_modules.py
"""
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import inventory  # noqa: E402

FAILURES = []


def check(condition, what):
    if not condition:
        FAILURES.append(what)
        print(f'FAIL: {what}')


def unit(functions):
    """A made-up generated translation unit: (address, mnemonics) per function."""
    out = []
    for address, mnemonics in functions:
        out.append(f'DEFINE_REX_FUNC(sub_{address:08X}) {{\n')
        for m in mnemonics:
            out.append(f'\t// {m} r3,r4\n\tctx.r3.u64 = ctx.r4.u64;\n')
        out.append('}\n\n')
    return ''.join(out)


def by_hand(address, call):
    """A title function a port defines itself, as SetIndices where it also starts the D3D self-test."""
    return (f'extern "C" void __imp__sub_{address}(PPCContext& __restrict ctx, uint8_t* base);\n'
            f'extern "C" void sub_{address}(PPCContext& __restrict ctx, uint8_t* base) {{\n'
            f'  if (ctx.r3.u32) {{\n    SawDevice(ctx, base, ctx.r3.u32);\n  }}\n  {call}\n}}\n')


def written_by_hand():
    """A bind written by hand counts under its address: not in a comment, not in code no build compiles."""
    xdk = '::any360::host::rexglue::xdk::'
    text = (by_hand('82000100', xdk + 'KIND(SetIndices)(ctx, base, &__imp__sub_82000100);')
            + by_hand('82000200', f'{xdk}D3dState<{xdk}d3d_state::SetIndices>(ctx, base,\n      &__imp__sub_82000200);')
            + by_hand('82000300', xdk + 'D3dGpuWaitStep(ctx, base, &__imp__sub_82000300);')
            + '#if defined(PORT_UNPROVEN)\n'
            + by_hand('82000400', xdk + 'KIND(DepthBias)(ctx, base, &__imp__sub_82000400);')
            + 'PORT_BIND(82000410, KIND(DepthBias))\n#endif\n'
            + by_hand('82000500', '// KIND(SetIndices)(ctx, base, &__imp__sub_82000500);\n  __imp__sub_82000500(ctx, base);')
            + by_hand('82000600', '/* xdk::KIND(SetIndices)(ctx, base,\n &__imp__sub_82000600); */ __imp__sub_82000600(ctx, base);')
            + by_hand('82000700', xdk + 'KIND(SetIndices)(ctx, base, &__imp__sub_82000100);')
            + '// void sub_82000800(PPCContext& ctx, uint8_t* base) { xdk::KIND(SetIndices)(ctx, base, &__imp__sub_82000800); }\n'
            + 'PORT_BIND(82000900, CrtFloor)\n')
    expected = {0x82000100: 'KIND', 0x82000200: 'D3dState', 0x82000300: 'D3dGpuWaitStep', 0x82000900: 'CrtFloor'}
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'src'
        src.mkdir()
        (src / 'natives.cpp').write_text(text, encoding='utf-8')
        (Path(tmp) / 'CMakeLists.txt').write_text('project(port)\n', encoding='utf-8')
        subprocess.run(['git', 'init', '-q', tmp], check=True, capture_output=True)
        found = {a: e['handler'] for a, e in inventory.bindings(src).items()}
        check(found == expected, f'binds written by hand: { {hex(a): h for a, h in found.items()} }')
        (Path(tmp) / 'CMakeLists.txt').write_text('add_compile_definitions(PORT_UNPROVEN)\n', encoding='utf-8')
        check({0x82000400, 0x82000410} <= set(inventory.bindings(src)), 'the same block, when a build defines its macro')


def main():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        exe, dll = root / 'default', root / 'game'
        exe.mkdir()
        dll.mkdir()
        (exe / 'title_recomp.0.cpp').write_text(unit([(0x92003000, ['mr', 'blr'])]), encoding='utf-8')
        (dll / 'title_recomp.0.cpp').write_text(unit([(0x88210000, ['li', 'addi', 'blr'])]), encoding='utf-8')
        (dll / 'title_recomp.1.cpp').write_text(unit([(0x88210100, ['blr'])]), encoding='utf-8')
        (dll / 'title_init.cpp').write_text('{ 0x88E6A354, __imp__XamInputGetState }\n', encoding='utf-8')

        check(inventory.generated_dirs(None) == [], 'no setting: no folder')
        check(inventory.generated_dirs(str(exe)) == [exe], 'one folder as a string')
        check(inventory.generated_dirs(exe) == [exe], 'one folder as a path')
        check(inventory.generated_dirs([str(exe), str(dll)]) == [exe, dll], 'a list keeps its order')

        files = inventory.generated_files([str(exe), str(dll)], '*_recomp.*.cpp')
        check([f.name for f in files] == ['title_recomp.0.cpp', 'title_recomp.0.cpp', 'title_recomp.1.cpp'],
              f'recomp files of both folders, folder by folder: {[str(f) for f in files]}')
        check(inventory.generated_files([str(exe), str(dll)], '*_init.cpp') == [dll / 'title_init.cpp'],
              'init files of every folder')

        one = inventory.functions(str(exe))
        check(one == {0x92003000: 2}, f'one folder: {one}')
        both = inventory.functions([str(exe), str(dll)])
        check(both == {0x92003000: 2, 0x88210000: 3, 0x88210100: 1}, f'every module: {both}')
        # A forward declaration of a title function (DECLARE_REX_FUNC) binds nothing; its definition does.
        port = [('src/a.cpp', 'DECLARE_REX_FUNC(sub_82000010);\nDEFINE_REX_FUNC(sub_82000020) {\n}\n'
                              'REX_HOOK_RAW(sub_82000030, Handler);\n')]
        check(sorted(inventory.bindings_in(port)) == [0x82000020, 0x82000030],
              f'a declaration is not a binding: {sorted(inventory.bindings_in(port))}')
    written_by_hand()
    if FAILURES:
        print(f'{len(FAILURES)} failure(s)')
        return 1
    print('inventory modules: all checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
