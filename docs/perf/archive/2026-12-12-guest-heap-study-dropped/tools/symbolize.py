# Offline symbolization of a profile.csv whose host rows were left as addresses: the rows inside the exe's image
# (base given) are named with llvm-symbolizer and their own time summed per function; title functions are the
# __imp__guest_base_sub_XXXXXXXX ones. Writes a profile.csv with kind=title rows for analyze.py.
# Usage: python -I symbolize.py <profile.csv> <exe> <base hex> <out.csv>
import csv
import re
import subprocess
import sys

src, exe, base, out = sys.argv[1], sys.argv[2], int(sys.argv[3], 16), sys.argv[4]
SYMBOLIZER = r'F:\VisualStudio\VC\Tools\Llvm\x64\bin\llvm-symbolizer.exe'
rows = list(csv.DictReader(open(src, encoding='utf-8', errors='replace')))
size = 0x10000000
inside = [(r, int(r['symbol'], 16) - base) for r in rows if r['kind'] == 'host' and re.fullmatch(r'[0-9A-Fa-f]{16}', r['symbol'] or '')
          and 0 <= int(r['symbol'], 16) - base < size]
query = '\n'.join('0x%X' % rva for _, rva in inside) + '\n'
res = subprocess.run([SYMBOLIZER, '--obj=' + exe, '--functions=linkage', '--no-inlines', '--adjust-vma=0'], input=query,
                     capture_output=True, text=True)
lines = res.stdout.split('\n')
names = []
i = 0
while i < len(lines) and len(names) < len(inside):
    if lines[i].strip() == '':
        i += 1
        continue
    names.append(lines[i].strip())
    i += 2
own = {}
total = 0.0
for (r, rva), name in zip(inside, names):
    ms = float(r['own_ms'] or 0)
    total += ms
    m = re.search(r'sub_([0-9A-F]{8})', name)
    key = m.group(1) if m else name
    own[key] = own.get(key, 0.0) + ms
with open(out, 'w', newline='', encoding='utf-8') as f:
    w = csv.writer(f)
    w.writerow(['kind', 'address', 'symbol', 'own_ms', 'total_ms', 'self_ms'])
    for k, ms in sorted(own.items(), key=lambda kv: -kv[1]):
        if re.fullmatch(r'[0-9A-F]{8}', k):
            w.writerow(['title', k, 'sub_' + k, '%.3f' % ms, '', ''])
titled = sum(ms for k, ms in own.items() if re.fullmatch(r'[0-9A-F]{8}', k))
print('rows in the image %d, named %d; %.0f ms in the image, %.0f ms in title functions' % (len(inside), len(names), total, titled))
for k, ms in sorted(own.items(), key=lambda kv: -kv[1])[:12]:
    print('  %10.1f ms  %s' % (ms, k[:100]))
