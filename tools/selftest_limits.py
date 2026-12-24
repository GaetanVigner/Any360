"""LIMITS.md rows from a D3D self-test log (d3d_selftest.txt): the output bound of each case.

A replacement has to store at least the bytes the title's own call changes. Its bound is the call floor (an empty
call through a pointer, xdk_limit_bench) plus those bytes at the host's fastest store rate (xdk_limit_bench's
XAudio fill rows). When the replacement writes another form (a case that normalizes, Any360's records for PM4) and changes\nfewer bytes, its count is the bound's instead. The title's time over that bound is the most speed any rewrite could reach; a row is printed
when that ceiling is under 100 (the 100x-or-limit rule, docs/perf/README.md) or with --all.

    python -I tools/selftest_limits.py <d3d_selftest.txt> --floor 1.006 --bandwidth 152 --source <archive> [--all]
"""
import argparse
import re
import sys

LINE = re.compile(r"^(?P<name>.+?)\s+\d+ calls, .*?median original (?P<title>[\d.]+) ns, native (?P<native>[\d.]+) ns"
                  r".*?original's output (?P<bytes>[\d.]+) B(?:, native's (?P<mine>[\d.]+) B)?")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("log")
    p.add_argument("--floor", type=float, required=True, help="call floor, ns")
    p.add_argument("--bandwidth", type=float, required=True, help="host store rate, bytes per ns")
    p.add_argument("--source", required=True, help="where the log is archived")
    p.add_argument("--measure", default="D3D native against the title")
    p.add_argument("--all", action="store_true")
    a = p.parse_args()
    rows, left = [], []
    with open(a.log, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = LINE.match(line.rstrip())
            if not m:
                continue
            title, native, out = float(m["title"]), float(m["native"]), float(m["bytes"])
            if m["mine"] is not None and float(m["mine"]) < out:
                out, whose = float(m["mine"]), "the replacement's call changes"
            else:
                whose = "the title's call changes"
            if native <= 0 or title <= 0:
                continue
            bound = a.floor + out / a.bandwidth
            ceiling = title / bound
            name = m["name"].strip()
            if ceiling < 100 or a.all:
                rows.append(f"| {name} | {a.measure} | {native:.1f} | {bound:.3f} | output: call floor {a.floor:.3f} ns "
                            f"+ {out:.0f} B {whose} (median) at {a.bandwidth:.0f} B/ns; title "
                            f"{title:.1f} ns, ceiling {ceiling:.1f}x ({a.source}) |")
            else:
                left.append(f"{name}: title {title:.1f} ns, bound {bound:.3f} ns, ceiling {ceiling:.0f}x")
    print("| Function | Measure | Any360 (ns) | Bound (ns) | Basis |")
    print("|---|---|---:|---:|---|")
    print("\n".join(rows))
    for line in left:
        print("left: " + line, file=sys.stderr)


if __name__ == "__main__":
    main()
