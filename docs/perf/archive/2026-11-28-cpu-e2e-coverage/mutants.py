"""Mutation check of cpu_e2e_tests on reached lines only: changes one integer constant of the translated header (+1),
rebuilds, runs the test in each mode given, counts the mutants each mode catches. Restores the header at the end.

The sites are the constants on lines of blocks a blocks file (cpu_e2e_tests blocks=<file>) marks reached; with
--new <other blocks file>, only those the other file does not mark reached (the lines aimed states add).

  python mutants.py <build folder> <count> <seed> <blocks file> [--new <blocks file>] --modes plain,aimed
  (run under start /affinity: ninja -j 2)"""
import random
import re
import shutil
import subprocess
import sys
from pathlib import Path

build = Path(sys.argv[1])
n, rng = int(sys.argv[2]), random.Random(int(sys.argv[3]))
args = sys.argv[4:]
modes = args[args.index('--modes') + 1].split(',')
others = args[args.index('--new') + 1] if '--new' in args else None


def reached_lines(path):
    lines = set()
    for row in Path(path).read_text().split('\n'):
        parts = row.split()
        if len(parts) == 5 and parts[4] == 'reached':
            lines.update(range(int(parts[2]), int(parts[3]) + 1))
    return lines


lines = reached_lines(args[0]) - (reached_lines(others) if others else set())
header = build / 'cpu' / 'generated' / 'cpu_e2e_translated.h'
saved = header.with_suffix('.h.orig')
shutil.copy(header, saved)
text = saved.read_text(encoding='utf-8')
rows = text.split('\n')
starts = [0]
for row in rows:
    starts.append(starts[-1] + len(row) + 1)
sites = [(starts[i - 1] + m.start(), starts[i - 1] + m.end(), m.group(1), i) for i in sorted(lines)
         if 'ANY360_CPU_' not in rows[i - 1] or 'ANY360_CPU_CALL' in rows[i - 1] or 'ANY360_CPU_TRAP' in rows[i - 1]
         for m in re.finditer(r'(?<=[ (,+-])(\d+)(?=u?[;),])', rows[i - 1])
         if not rows[i - 1][max(0, m.start() - 6):m.start()].endswith(('ctx.r', 'ctx.f', 'ctx.cr', 'loc_'))]
print(f'{len(lines)} lines, {len(sites)} sites', flush=True)
vs = r'F:\VisualStudio\Common7\Tools\Launch-VsDevShell.ps1'


def build_it():
    return subprocess.run(['powershell', '-NoProfile', '-Command',
                           f'& {{ . {vs} -Arch amd64 -SkipAutomaticLocation | Out-Null; ninja -j 2 -C {build} cpu/cpu_e2e_tests.exe }}'],
                          capture_output=True, text=True).returncode


caught = {m: 0 for m in modes}
picked = rng.sample(sites, min(n, len(sites)))
try:
    for k, (start, end, digits, line) in enumerate(picked):
        value = int(digits)
        header.write_text(text[:start] + str(value + 1) + text[end:], encoding='utf-8')
        if build_it():
            print(f'mutant {k} line {line}: build failed')
            continue
        results = []
        for mode in modes:
            command = [str(build / 'cpu' / 'cpu_e2e_tests.exe'), '64'] + (['plain'] if mode == 'plain' else [])
            hit = subprocess.run(command, capture_output=True, text=True, timeout=1800).returncode != 0
            caught[mode] += hit
            results.append(f'{mode} {"caught" if hit else "MISSED"}')
        print(f'mutant {k} line {line}: {value} -> {value + 1}: {", ".join(results)} | {rows[line - 1].strip()}',
              flush=True)
finally:
    shutil.copy(saved, header)
    saved.unlink()
    header.touch()
    build_it()
print('mutants: ' + ', '.join(f'{mode} {caught[mode]} of {len(picked)} caught' for mode in modes))
