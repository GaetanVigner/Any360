import glob, os, re, sys, hashlib

def bodies(d):
    out = {}
    for f in glob.glob(os.path.join(d, "*_recomp.*.cpp")):
        name, buf = None, []
        with open(f, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                m = re.match(r"^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((\w+)\)", line)
                if m:
                    if name: out[name] = hashlib.sha1("".join(buf).encode()).hexdigest()
                    name, buf = m.group(1), [line]
                elif name:
                    buf.append(line)
        if name: out[name] = hashlib.sha1("".join(buf).encode()).hexdigest()
    return out

a, b = bodies(sys.argv[1]), bodies(sys.argv[2])
print("functions", len(a), len(b))
print("only in first", len(set(a) - set(b)), "only in second", len(set(b) - set(a)))
diff = [k for k in a if k in b and a[k] != b[k]]
print("bodies differing", len(diff), diff[:5])
