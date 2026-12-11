import re, sys
head = re.compile(r"^=== round (\d+) (\S+) (\S+) (\S+)$")
line = re.compile(r"gfx_pipeline_bench: (whole|libraries): (time to a pipeline|libraries all there \(linked only\)): "
                  r"(\d+) pipelines, median ([\d.]+) us, p99 ([\d.]+) us, largest ([\d.]+) us, sum ([\d.]+) ms")
cur, out = None, {}
for t in open(sys.argv[1], encoding="utf-8", errors="replace"):
    t = t.strip()
    m = head.match(t)
    if m:
        cur = m.groups()
        continue
    m = line.match(t)
    if m and cur:
        k = "ready" if m.group(2).startswith("time") else "link"
        out[(cur[1], cur[2], cur[0], m.group(1), k)] = (int(m.group(3)), float(m.group(4)), float(m.group(5)), float(m.group(7)))
f = lambda x: f"{x[0]} / {x[1] / 1000:.1f} / {x[2] / 1000:.1f} / {x[3] / 1000:.2f}" if x else "-"
print("| GPU | title | round (mode run first) | whole: n / median ms / p99 ms / sum s | libraries: n / median ms / p99 ms / sum s | linked only: n / median us |")
print("|---|---|---|---|---|---|")
for gpu in ("NVIDIA", "Radeon"):
    for title in ("TDU", "Crackdown", "Simpsons", "CoDBO", "SplitSecond", "MirrorsEdge"):
        for r in ("0", "1", "2"):
            w, l, k = (out.get((gpu, title, r, m, kind)) for m, kind in (("whole", "ready"), ("libraries", "ready"), ("libraries", "link")))
            print(f"| {gpu} | {title} | {r} ({'whole' if int(r) % 2 == 0 else 'libraries'}) | {f(w)} | {f(l)} | "
                  f"{k[0] if k else '-'} / {k[1] if k else '-'} |")
