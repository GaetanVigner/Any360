import glob, os, re, statistics, sys
from collections import defaultdict

# usage: aggregate.py <dir>: medians over dispatch_run{1,2,3}_<title>.txt (warm runs)
d = sys.argv[1]
rows = defaultdict(list)
for f in sorted(glob.glob(os.path.join(d, "dispatch_run[0-9]_*.txt"))):
    title = f.rsplit("_", 1)[1][:-4]
    case = None
    for line in open(f, encoding="utf-16" if open(f, "rb").read(2) in (b"\xff\xfe", b"\xfe\xff") else "utf-8", errors="replace"):
        m = re.match(r"cpu_dispatch_bench: (\d+) distinct targets?, (.*)", line)
        if m:
            case = (int(m.group(1)), "vtable" if "vtable" in m.group(2) else "register")
            continue
        m = re.match(r"cpu_dispatch_bench:\s+(.+?)\s+([\d.]+) ns\s+([\d.]+) cycles", line)
        if m and case:
            rows[(title, case, m.group(1).strip())].append((float(m.group(2)), float(m.group(3))))
print("| title | distinct | target | variant | runs | ns (median) | cycles (median) |")
print("|---|---|---|---|---|---|---|")
for k in sorted(rows):
    v = rows[k]
    print("| %s | %d | %s | %s | %d | %.3f | %.2f |" % (k[0], k[1][0], k[1][1], k[2], len(v),
          statistics.median(x[0] for x in v), statistics.median(x[1] for x in v)))
# ceilings: recompiled / direct and recompiled / pointer, per title and case
print()
print("| title | distinct | target | recompiled / direct | recompiled / pointer |")
print("|---|---|---|---|---|")
cases = sorted({(k[0], k[1]) for k in rows})
for t, c in cases:
    rec = rows.get((t, c, "recompiled dispatch (= Any360's binding)"))
    dr = rows.get((t, c, "direct call (target known)"))
    pt = rows.get((t, c, "host pointer call (no table)"))
    if rec and dr and pt:
        r = statistics.median(x[1] for x in rec)
        print("| %s | %d | %s | %.2fx | %.2fx |" % (t, c[0], c[1], r / statistics.median(x[1] for x in dr),
                                                   r / statistics.median(x[1] for x in pt)))
