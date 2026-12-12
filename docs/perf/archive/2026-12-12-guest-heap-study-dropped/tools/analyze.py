# Allocator families' time in a profile (any360/host/profiler.h profile.csv).
# Usage: python -I analyze.py <title> <profile.csv> <seconds>
import csv
import sys

title, path, seconds = sys.argv[1], sys.argv[2], float(sys.argv[3])
# Each family's own time summed (exclusive, so no function is counted twice): listed functions, or a code range.
FAMILIES = {
    'crackdown': {
        'XDK heap (RtlAllocateHeap / RtlFreeHeap / RtlReAllocateHeap, code 82747400-8274A800)': ('range', 0x82747400, 0x8274A800),
        'CRT malloc / free / realloc (82ABB658, 82AB81A0, 82AC18F8)': ('own', ['82ABB658', '82AB81A0', '82AC18F8']),
        'XPhysicalAlloc / XPhysicalFree / protect (827424B8, 82742550, 82742540)': ('own', ['827424B8', '82742550', '82742540']),
        'game allocator (alloc 82381650 / 82380A78 / 823808C8, free 82380C78, 82380BC0)': ('own', ['82381650', '82380A78', '823808C8', '82380C78', '82380BC0', '823807D0', '82380DB0', '8237F440', '8237F740']),
    },
    'simpsons': {
        'XDK heap (code 82435000-82439400)': ('range', 0x82435000, 0x82439400),
        'CRT malloc / free (82A3E6D0, 82A3EA40)': ('own', ['82A3E6D0', '82A3EA40']),
        'game operator new / delete (822377E8, 82237608)': ('own', ['822377E8', '82237608']),
    },
    'tdu': {
        'XDK heap (code 82697300-8269B900)': ('range', 0x82697300, 0x8269B900),
        'XMemAlloc / XMemFree (8269B978, 8269BA10)': ('own', ['8269B978', '8269BA10']),
        'game allocator (8244DFF0, 8244DF80, 82602288 / 82602340 locks)': ('own', ['8244DFF0', '8244DF80']),
    },
}
rows = [r for r in csv.DictReader(open(path, encoding='utf-8', errors='replace')) if r['kind'] == 'title']
by = {}
for r in rows:
    a = r['address'].upper()
    if a not in by:
        by[a] = r
num = lambda v: float(v) if v else 0.0
title_own = sum(num(r['own_ms']) for r in by.values())
print('%s: %.0f s profiled, title functions %.1f ms/s of one core' % (title, seconds, title_own / seconds))
for name, spec in FAMILIES[title].items():
    if spec[0] == 'range':
        ms = sum(num(r['own_ms']) for a, r in by.items() if spec[1] <= int(a, 16) < spec[2])
        hit = [a for a, r in by.items() if spec[1] <= int(a, 16) < spec[2]]
    else:
        ms = sum(num(by[a]['own_ms']) for a in spec[1] if a in by)
        hit = [a for a in spec[1] if a in by]
    print('  %-90s %7.2f ms/s  %5.2f%% of title time  (sampled: %s)' % (name, ms / seconds, 100 * ms / title_own if title_own else 0, ','.join(hit) or 'none'))


