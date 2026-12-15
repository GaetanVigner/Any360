import re, sys, glob, statistics
root = sys.argv[1]
for gpu in ('NVIDIA', 'Radeon'):
    for v in ('copy', 'fused'):
        tot, dep, cop = [], [], []
        for f in sorted(glob.glob(f'{root}/bench-{gpu}-{v}-*.txt')):
            b = open(f, 'rb').read(); t = b.decode('utf-16' if b[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8', errors='replace')
            for m in re.finditer(r'pass (\d+): GPU ([\d.]+) ms a frame running', t):
                if m.group(1) != '0':
                    tot.append(float(m.group(2)))
            for m in re.finditer(r'pass (\d+): GPU ms a frame by kind:.*?depth resolves ([\d.]+) texture copies ([\d.]+)', t):
                if m.group(1) != '0':
                    dep.append(float(m.group(2)))
                    cop.append(float(m.group(3)))
        med = lambda a: statistics.median(a) if a else float('nan')
        print(f'{gpu} {v}: GPU {med(tot):.2f} ms/frame, depth resolves {med(dep):.2f}, texture copies {med(cop):.2f} (n={len(tot)})')
