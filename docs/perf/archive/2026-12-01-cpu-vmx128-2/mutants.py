"""Mutation check of a cpu_e2e_tests set, on its vector statements: changes one integer of a line of the translated
header that holds vector code (a register number, a shuffle or blend immediate, a mask index, an address offset), or
swaps a vector operation for another of its kind, rebuilds, runs the test, counts how many mutants it catches.
Restores the header at the end.

  python -I mutants.py <build dir> <title suffix, "" or _crackdown> <count> <seed>
"""
import random
import re
import shutil
import subprocess
import sys
from pathlib import Path

build = Path(sys.argv[1])
suffix = sys.argv[2]
folder = build / 'cpu' / 'generated' / suffix.lstrip('_')
header = folder / 'cpu_e2e_translated.h'
target = f'cpu/cpu_e2e_tests{suffix}.exe'
saved = header.with_suffix('.h.orig')
shutil.copy(header, saved)
text = saved.read_text(encoding='utf-8')
VECTOR = re.compile(r'vTemp|ctx\.v[0-9]+\.|_mm_|Vmaddfp|Vnmsubfp|Vmsum|PermEpi8|PermutePs|SaveVmx|RestVmx|lanes\.u8')
SWAPS = [('_mm_add_ps', '_mm_sub_ps'), ('_mm_sub_ps', '_mm_add_ps'), ('_mm_mul_ps', '_mm_add_ps'),
         ('_mm_unpackhi_epi32', '_mm_unpacklo_epi32'), ('_mm_unpacklo_epi32', '_mm_unpackhi_epi32'),
         ('Vmsum3fp', 'Vmsum4fp'), ('Vmsum4fp', 'Vmsum3fp'), ('VectorMaskL', 'VectorMaskR'), ('_mm_or_si128', '_mm_xor_si128'),
         ('_mm_and_si128', '_mm_or_si128'), ('Vmaddfp', 'Vnmsubfp')]
line_starts = [0] + [m.end() for m in re.finditer('\n', text)]
vector_lines = {i for i, line in enumerate(text.split('\n')) if VECTOR.search(line) and not line.lstrip().startswith('using')}
sites = []
for m in re.finditer(r'(?<=[ (,+v-])(\d+)(?=u?[;),.\] ])', text):
    line = text.count('\n', 0, m.start())
    if line in vector_lines and not text[max(0, m.start() - 6):m.start()].endswith(('ctx.r', 'ctx.f', 'ctx.cr', 'loc_')):
        sites.append(('number', m.start(), m.end(), m.group(1)))
for old, new in SWAPS:
    for m in re.finditer(re.escape(old) + r'\(', text):
        if text.count('\n', 0, m.start()) in vector_lines:
            sites.append(('swap', m.start(), m.start() + len(old), new))
rng = random.Random(int(sys.argv[4]) if len(sys.argv) > 4 else 1)
n = int(sys.argv[3]) if len(sys.argv) > 3 else 20
caught = 0


def build_it():
    return subprocess.run(['ninja', '-j', '2', '-C', str(build), target], capture_output=True, text=True).returncode


try:
    for k in range(n):
        kind, start, end, value = rng.choice(sites)
        replacement = str(int(value) + 1) if kind == 'number' else value
        mutated = text[:start] + replacement + text[end:]
        line = text.count('\n', 0, start) + 1
        header.write_text(mutated, encoding='utf-8')
        if build_it():
            print(f'mutant {k} line {line}: build failed', flush=True)
            continue
        t = subprocess.run([str(build / target)], capture_output=True, text=True, timeout=900)
        hit = t.returncode != 0
        caught += hit
        print(f'mutant {k} line {line}: {text[start:end]} -> {replacement}: {"caught" if hit else "MISSED"} | '
              f'{text.splitlines()[line - 1].strip()[:150]}', flush=True)
finally:
    shutil.copy(saved, header)
    saved.unlink()
    header.touch()
    build_it()
print(f'mutants: {caught} of {n} caught')
