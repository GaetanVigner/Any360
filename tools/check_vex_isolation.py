#!/usr/bin/env python3
"""Checks that code built for a newer host instruction set (VEX-encoded: AVX, FMA) stays inside the objects that
call it: in each object, every function holding a VEX instruction must be local (static, anonymous namespace). A
function of external or COMDAT linkage with VEX code can be the one the linker keeps for every unit, and code built
for the baseline (SSE4.1) would then run it on a host without the instruction set. Exits non-zero on such a
function.

  python -I tools/check_vex_isolation.py --llvm <folder of llvm-nm and llvm-objdump> <object>...
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

FUNCTION = re.compile(r'^[0-9a-f]+ <(.+)>:$')
INSTRUCTION = re.compile(r'^\s+[0-9a-f]+:\s+([a-z][a-z0-9]*)')
NOT_VEX = {'verr', 'verw'}


def external_symbols(nm, obj):
    out = subprocess.run([str(nm), '--extern-only', '--defined-only', '--format=just-symbols', str(obj)],
                         check=True, capture_output=True, text=True).stdout
    return {line.strip() for line in out.splitlines() if line.strip()}


def vex_functions(objdump, obj):
    out = subprocess.run([str(objdump), '-d', '--no-show-raw-insn', str(obj)],
                         check=True, capture_output=True, text=True).stdout
    found, current = set(), None
    for line in out.splitlines():
        m = FUNCTION.match(line)
        if m:
            current = m.group(1)
            continue
        m = INSTRUCTION.match(line)
        if m and current and m.group(1).startswith('v') and m.group(1) not in NOT_VEX:
            found.add(current)
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--llvm', type=Path, required=True)
    parser.add_argument('objects', nargs='+', help='object files; a CMake list (a;b) counts as several')
    args = parser.parse_args()
    args.objects = [Path(o) for arg in args.objects for o in arg.split(';') if o]
    nm, objdump = args.llvm / 'llvm-nm.exe', args.llvm / 'llvm-objdump.exe'
    if not nm.exists():
        nm, objdump = args.llvm / 'llvm-nm', args.llvm / 'llvm-objdump'
    leaks, local = [], 0
    for obj in args.objects:
        vex = vex_functions(objdump, obj)
        shared = vex & external_symbols(nm, obj)
        leaks += [f'{obj.name}: {name}' for name in sorted(shared)]
        local += len(vex - shared)
    for leak in leaks:
        print(f'check_vex_isolation: external function with VEX code: {leak}')
    print(f'check_vex_isolation: {len(args.objects)} objects, {local} local functions with VEX code, '
          f'{len(leaks)} external')
    return 1 if leaks else 0


if __name__ == '__main__':
    sys.exit(main())
