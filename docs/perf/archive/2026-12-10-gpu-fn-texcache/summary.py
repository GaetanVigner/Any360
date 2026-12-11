"""Medians of the A/B runs ab.ps1 wrote: one table a lane, base against new, every scene.

usage: python -I summary.py <dir with A/ and B/>
"""
import json
import pathlib
import re
import statistics
import sys

TEX = re.compile(r"textures ([0-9.]+): hash ([0-9.]+), load ([0-9.]+), staging ([0-9.]+)")
FIELDS = [("fps", "FPS"), ("median_ms", "median ms"), ("p10_fps", "10% low"), ("p1_fps", "1% low"),
          ("cpu_pct", "CPU %"), ("gpu_pct", "GPU %"), ("private_mb", "MB")]


def load(lane_dir):
    data = {}
    for f in sorted(lane_dir.glob("*.json")):
        scene, rest = f.stem.rsplit("_", 1)
        variant, _ = rest.split("-")
        try:
            d = json.loads(f.read_text())
        except ValueError:
            continue
        row = {k: float(d[k]) for k, _ in FIELDS}
        row["textures"] = float(d["ms"].get("textures", 0))
        row["uploads"] = float(d["per_frame"].get("texture_uploads", 0))
        log = f.with_suffix(".log")
        raw = log.read_bytes() if log.exists() else b""
        text = raw.decode("utf-16", errors="replace") if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else raw.decode(errors="replace")
        m = TEX.search(text)
        row["hash"], row["load"], row["staging"] = (float(m[2]), float(m[3]), float(m[4])) if m else (0.0, 0.0, 0.0)
        data.setdefault(scene, {}).setdefault(variant, []).append(row)
    return data


def main():
    root = pathlib.Path(sys.argv[1])
    for lane in ("A", "B"):
        lane_dir = root / lane
        if not lane_dir.exists():
            continue
        data = load(lane_dir)
        print(f"\nLane {lane} ({'NVIDIA, cores 8-11' if lane == 'A' else 'Radeon, cores 14-15'}), medians of the runs, base -> new")
        print("| scene | runs | " + " | ".join(n for _, n in FIELDS) + " | textures ms (hash / load / staging) | uploads |")
        print("|---|---|" + "---|" * (len(FIELDS) + 2))
        worse = []
        for scene, variants in data.items():
            if "base" not in variants or "new" not in variants:
                continue
            med = {v: {k: statistics.median(r[k] for r in rows) for k in rows[0]} for v, rows in variants.items()}
            b, n = med["base"], med["new"]
            cells = [f"{b[k]:.1f} -> {n[k]:.1f}" if k != "median_ms" else f"{b[k]:.2f} -> {n[k]:.2f}" for k, _ in FIELDS]
            tex = (f"{b['textures']:.3f} ({b['hash']:.3f} / {b['load']:.3f} / {b['staging']:.3f}) -> "
                   f"{n['textures']:.3f} ({n['hash']:.3f} / {n['load']:.3f} / {n['staging']:.3f})")
            runs = f"{len(variants['base'])}/{len(variants['new'])}"
            print(f"| {scene} | {runs} | " + " | ".join(cells) + f" | {tex} | {b['uploads']:.2f} -> {n['uploads']:.2f} |")
            for k in ("p10_fps", "p1_fps"):
                if n[k] < b[k] * 0.97:
                    worse.append(f"{scene} {k} {b[k]:.1f} -> {n[k]:.1f} ({100 * (n[k] / b[k] - 1):+.1f}%)")
        print("lows more than 3% lower: " + ("; ".join(worse) if worse else "none"))


if __name__ == "__main__":
    main()
