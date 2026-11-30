#!/usr/bin/env python3
"""Any360 against ReXGlue on a replayed route: frame rate, median frame time, 10% / 1% lows and private memory of the
report periods inside a fixed window of each launch (seconds from the log's first line), from both report lines:

  Any360's GPU:  "Any360: N FPS with the diagnostics off ... frame times: median X ms (..), 10% low Y FPS, 1% low Z FPS
                  ... slowest frame S ms ... M MB private"
  ReXGlue's GPU: "Any360: the runtime's GPU: N FPS (VdSwap calls); frame times: median X ms (..), 10% low Y FPS,
                  1% low Z FPS; slowest frame S ms, K over 18 ms; M MB private"

Both are VdSwap-to-VdSwap frame times of the title. Per variant: mean / median / min of the periods, per-launch means,
and each variant against the first by a rank test (Mann-Whitney z on the periods).

  python bench_window.py <runs> <logs dir> [--start 40] [--end 100]
"""
import argparse, math, re, statistics
from datetime import datetime
from pathlib import Path

RUN = re.compile(r'^\ufeff?=== (?P<variant>.+?)(?: #\d+)? \((?P<log>[^()]+\.log)\)')
TS = re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\]')
OFF = re.compile(r'Any360: (?P<fps>[\d.]+) FPS with the diagnostics off .*?frame times: median (?P<median>[\d.]+) ms '
                 r'\([\d.]+ FPS\), 10% low (?P<p10>[\d.]+) FPS, 1% low (?P<p1>[\d.]+) FPS.*?slowest frame '
                 r'(?P<slowest>[\d.]+) ms.*?(?P<private>\d+) MB private')
RT = re.compile(r"Any360: the runtime's GPU: (?P<fps>[\d.]+) FPS \(VdSwap calls\); frame times: median (?P<median>[\d.]+) ms "
                r"\([\d.]+ FPS\), 10% low (?P<p10>[\d.]+) FPS, 1% low (?P<p1>[\d.]+) FPS; slowest frame (?P<slowest>[\d.]+) ms"
                r".*?(?P<private>\d+) MB private")
KEYS = ('fps', 'median', 'p10', 'p1', 'slowest', 'private')


def periods(log, start, end):
    first, out = None, []
    for line in log.read_text(encoding='utf-8', errors='replace').splitlines():
        t = TS.match(line)
        if not t:
            continue
        when = datetime.strptime(t.group(1)[:23], '%Y-%m-%d %H:%M:%S.%f')
        first = first or when
        s = (when - first).total_seconds()
        m = OFF.search(line) or RT.search(line)
        if m and start <= s <= end:
            out.append(dict({k: float(m.group(k)) for k in KEYS}, t=s))
    return out


def ranks_z(a, b):
    both = sorted([(v, 0) for v in a] + [(v, 1) for v in b])
    r, i = [0.0] * len(both), 0
    while i < len(both):
        j = i
        while j + 1 < len(both) and both[j + 1][0] == both[i][0]:
            j += 1
        for k in range(i, j + 1):
            r[k] = (i + j) / 2 + 1
        i = j + 1
    ra = sum(r[k] for k, (_, g) in enumerate(both) if g == 0)
    n1, n2 = len(a), len(b)
    u = ra - n1 * (n1 + 1) / 2
    sd = math.sqrt(n1 * n2 * (n1 + n2 + 1) / 12)
    return (u - n1 * n2 / 2) / sd if sd else 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('runs'); ap.add_argument('logs')
    ap.add_argument('--start', type=float, default=40); ap.add_argument('--end', type=float, default=100)
    a = ap.parse_args()
    variants = {}
    for line in Path(a.runs).read_text(encoding='utf-8-sig', errors='replace').splitlines():
        m = RUN.match(line)
        if m:
            variants.setdefault(m.group('variant'), []).append(m.group('log'))
    data, launches = {}, {}
    for v, logs in variants.items():
        print(f'{v}: {len(logs)} launches')
        allp = []
        for log in logs:
            p = periods(Path(a.logs) / log, a.start, a.end)
            allp += p
            if p:
                launches.setdefault(v, []).append({k: statistics.mean(x[k] for x in p) for k in KEYS})
            if p:
                print(f'  {log}: {len(p)} periods, FPS {statistics.mean(x["fps"] for x in p):.1f}, '
                      f'median {statistics.mean(x["median"] for x in p):.2f} ms, 10% low {statistics.mean(x["p10"] for x in p):.1f}, '
                      f'1% low {statistics.mean(x["p1"] for x in p):.1f}, slowest {max(x["slowest"] for x in p):.1f} ms, '
                      f'private max {max(x["private"] for x in p):.0f} MB')
            else:
                print(f'  {log}: no period in the window')
        data[v] = allp
        if allp:
            def s(k):
                xs = [x[k] for x in allp]
                return f'mean {statistics.mean(xs):.1f} (median {statistics.median(xs):.1f}, min {min(xs):.1f}, max {max(xs):.1f})'
            print(f'  periods {len(allp)}: FPS {s("fps")}; median ms {s("median")}; 10% low {s("p10")}; 1% low {s("p1")}; '
                  f'private MB {s("private")}')
    names = list(data)
    for other in names[1:]:
        zs = ', '.join(f'{k} z {ranks_z([x[k] for x in data[other]], [x[k] for x in data[names[0]]]):+.2f}' for k in KEYS)
        print(f'{other} against {names[0]}, periods (not independent: nested in launches): {zs}')
        zs = ', '.join(f'{k} z {ranks_z([x[k] for x in launches[other]], [x[k] for x in launches[names[0]]]):+.2f}' for k in KEYS)
        print(f'{other} against {names[0]}, launch means (the test to quote): {zs}')
    for v in names:
        print(f'{v}: slowest frame of a 5-s period, median {statistics.median(x["slowest"] for x in data[v]):.1f} ms, '
              f'90th percentile {sorted(x["slowest"] for x in data[v])[int(0.9 * (len(data[v]) - 1))]:.1f} ms')


if __name__ == '__main__':
    main()
