import re, sys, glob, os, statistics

# usage: entries.py <generated dir> <out file>
src, out = sys.argv[1], sys.argv[2]
pat = re.compile(r"\{\s*0x([0-9A-Fa-f]{8}),\s*sub_")
addrs = set()
for f in glob.glob(os.path.join(src, "*init*.cpp")):
    with open(f, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            m = pat.search(line)
            if m:
                addrs.add(int(m.group(1), 16))
addrs = sorted(addrs)
with open(out, "w") as fh:
    fh.write("\n".join("%08X" % a for a in addrs))
gaps = [b - a for a, b in zip(addrs, addrs[1:])]
print("%s: %d entries, median gap %d B" % (os.path.basename(out), len(addrs), statistics.median(gaps)))
print("  share an 8-byte-table line (gap < 32 B): %.2f%%" % (100 * sum(g < 32 for g in gaps) / len(gaps)))
print("  share a 4-byte-table line (gap < 64 B):  %.2f%%" % (100 * sum(g < 64 for g in gaps) / len(gaps)))
span = addrs[-1] - addrs[0]
print("  pages touched: 8-byte table %d, 4-byte table %d (4 KB)" % (len({(a - addrs[0]) * 2 // 4096 for a in addrs}), len({(a - addrs[0]) // 4096 for a in addrs})))
