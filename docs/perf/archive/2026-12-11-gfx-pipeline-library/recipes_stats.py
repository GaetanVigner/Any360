import os, struct, sys

MAGIC_V2 = None
MAX_SHADERS = 1 << 16
MAX_WORDS = 1 << 20
MAX_COUNT = 4096  # PipelineRecipeStore::kMaxEntries
RECIPE_BYTES = 128
ENTRY_BYTES = RECIPE_BYTES + 16
U32_FIELDS = ("vs_type ps_type l0 l1 l2 l3 topology cull front polygon depth_control depth_format "
              "c0 c1 c2 c3 b0 b1 b2 b3 color_masks restart samples view_mask").split()


def check(path):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        head = f.read(20)
        if len(head) < 20:
            return "short header"
        magic = head[:8]
        recipe_bytes, _, shader_count = struct.unpack_from("<III", head, 8)
        if magic != b"A360RCP2":
            return f"magic {magic!r} (only A360RCP2 is read)"
        if recipe_bytes != RECIPE_BYTES:
            return f"recipe bytes {recipe_bytes} (format other than the current {RECIPE_BYTES})"
        if shader_count > MAX_SHADERS:
            return f"shader count {shader_count}"
        off = 20
        for _ in range(shader_count):
            f.seek(off)
            rec = f.read(16)
            if len(rec) < 16:
                return "truncated shader table"
            _, _, words = struct.unpack("<IQI", rec)
            if words > MAX_WORDS:
                return f"shader of {words} words"
            off += 16 + 4 * words
            if off > size:
                return "shader table past the end"
        f.seek(off)
        raw = f.read(4)
        if len(raw) < 4:
            return "no entry count"
        (count,) = struct.unpack("<I", raw)
        off += 4
        if count > MAX_COUNT:
            return f"entry count {count} > {MAX_COUNT}"
        if count * ENTRY_BYTES != size - off:
            return f"{count} entries of {ENTRY_BYTES} != {size - off} bytes left"
        return (off, count)


def stats(path, off, count):
    keys = {k: set() for k in ("shader_pairs", "vs", "ps", "vertex_input", "pre_raster", "pre_raster_dyn",
                                "fragment", "fragment_dyn", "output")}
    with open(path, "rb") as f:
        f.seek(off)
        for _ in range(count):
            e = f.read(ENTRY_BYTES)
            vh, vm, ph, pm = struct.unpack_from("<4Q", e, 0)
            r = dict(zip(U32_FIELDS, struct.unpack_from("<%dI" % len(U32_FIELDS), e, 32)))
            vs, ps = (r["vs_type"], vh, vm), (r["ps_type"], ph, pm)
            lay = (r["l0"], r["l1"], r["l2"], r["l3"])
            keys["shader_pairs"].add((vs, ps, lay))
            keys["vs"].add(vs)
            keys["ps"].add(ps)
            keys["vertex_input"].add((r["topology"], r["restart"]))
            keys["pre_raster"].add((vs, lay, r["cull"], r["front"], r["polygon"], r["view_mask"]))
            keys["pre_raster_dyn"].add((vs, lay, r["polygon"], r["view_mask"]))
            keys["fragment"].add((ps, lay, r["depth_control"], r["samples"], r["view_mask"]))
            keys["fragment_dyn"].add((ps, lay, r["samples"], r["view_mask"]))
            keys["output"].add(tuple(r[k] for k in ("c0", "c1", "c2", "c3", "b0", "b1", "b2", "b3", "color_masks",
                                                     "depth_format", "samples", "view_mask")))
    n = {k: len(v) for k, v in keys.items()}
    libs = n["vertex_input"] + n["pre_raster"] + n["fragment"] + n["output"]
    return f"recipes={count} " + " ".join(f"{k}={v}" for k, v in n.items()) + f" libraries={libs}"


for path in sys.argv[1:]:
    verdict = check(path)
    if isinstance(verdict, str):
        print(f"SKIP {path}: {verdict}")
        continue
    print(f"{path}\n  {stats(path, *verdict)}")
