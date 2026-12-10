"""Data-path functions' ms a frame from cpu_profile CSVs (cycles by thread and function) and the bench logs' FPS.
usage: python rank.py <inv dir> [lane-prefix ...]"""
import collections, csv, glob, os, re, sys

DATA = re.compile(r'TextureCache|Untile|Tiled|Swap|Endian|WriteBack|MemExport|LandMemExports|Upload|Staging|Readback|'
                  r'ReadVideoMemory|memcpy|memmove|Indices|MarkWritten|MemoryChanged|NtProtectVirtualMemory|'
                  r'KiUserExceptionDispatcher|Watch|Fault|Hash|XXH|Vertex|Fetch|LoadLevel|Convert|Decode|Dxt|Resolve',
                  re.I)

d = sys.argv[1]
prefixes = sys.argv[2:] or ['laneA', 'small']
rows = collections.defaultdict(dict)
for pre in prefixes:
    for log in sorted(glob.glob(os.path.join(d, pre + '-*.log'))):
        if log.endswith('.prof.log'):
            continue
        tag = os.path.basename(log)[:-4]
        prof, profcsv = log[:-4] + '.prof.txt', log[:-4] + '.prof.txt.csv'
        if not os.path.exists(profcsv):
            print(f'{tag}: no profile')
            continue
        text = open(log, encoding='utf-8', errors='replace').read()
        fps = float(re.search(r'any360_bench: ([\d.]+) FPS, median', text).group(1))
        head = open(prof, encoding='utf-8', errors='replace').read()
        m = re.search(r'(\d+) s sampled.*?used ([\d,.]+) processors', head)
        seconds, procs = float(m.group(1)), float(m.group(2).replace(',', '.'))
        cycles = collections.Counter()
        total = 0
        for r in csv.DictReader(open(profcsv, encoding='utf-8', errors='replace')):
            c = int(r['cycles'])
            cycles[r['function']] += c
            total += c
        hz = total / (procs * seconds)
        frames = fps * seconds
        for fn, c in cycles.items():
            if DATA.search(fn):
                rows[fn][tag] = c / hz / frames * 1e3
tags = sorted({t for v in rows.values() for t in v})
ranked = sorted(rows.items(), key=lambda kv: -sum(kv[1].values()))
print('function | ' + ' | '.join(tags))
for fn, v in ranked[:40]:
    print(f'{fn[:90]} | ' + ' | '.join(f"{v.get(t, 0):.4f}" for t in tags))
