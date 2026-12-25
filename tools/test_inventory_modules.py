#!/usr/bin/env python3
"""tools/inventory.py over a title made of several code modules: "generated" as one folder or a list of folders (an
executable plus its XEX DLLs, each recompiled into its own folder), on made-up generated code. Exits 1 on a failure.

  python -I tools/test_inventory_modules.py
"""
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
    if FAILURES:
        print(f'{len(FAILURES)} failure(s)')
        return 1
    print('inventory modules: all checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
