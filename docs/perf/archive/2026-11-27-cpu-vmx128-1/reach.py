"""For each line given, inserts an abort before it in the translated e2e header of a set, rebuilds, runs: reached or not.

  python -I reach.py <build dir> <title suffix, "" or _crackdown> <line> [<line> ...]
"""
import shutil
import subprocess
import sys
from pathlib import Path

build = Path(sys.argv[1])
suffix = sys.argv[2]
header = build / 'cpu' / 'generated' / suffix.lstrip('_') / 'cpu_e2e_translated.h'
target = f'cpu/cpu_e2e_tests{suffix}.exe'
saved = header.with_suffix('.h.orig')
shutil.copy(header, saved)
lines = saved.read_text(encoding='utf-8').split('\n')


def build_it():
    return subprocess.run(['ninja', '-j', '2', '-C', str(build), target], capture_output=True, text=True).returncode


try:
    for n in map(int, sys.argv[3:]):
        header.write_text('\n'.join(lines[:n - 1] + ['  std::abort();'] + lines[n - 1:]), encoding='utf-8')
        if build_it():
            print(n, 'build failed')
            continue
        t = subprocess.run([str(build / target)], capture_output=True, text=True, timeout=900)
        func = next(l for l in reversed(lines[:n]) if l.startswith('inline void sub_'))
        print(n, 'reached' if t.returncode else 'NOT reached', '|', func.strip()[:60], flush=True)
finally:
    shutil.copy(saved, header)
    saved.unlink()
    header.touch()
    build_it()
