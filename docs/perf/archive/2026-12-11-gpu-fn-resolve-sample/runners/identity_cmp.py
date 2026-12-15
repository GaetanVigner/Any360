import sys, os, filecmp
root = sys.argv[1]
total_diff = 0
for gpu in sorted(os.listdir(root)):
    g = os.path.join(root, gpu)
    if not os.path.isdir(g):
        continue
    same = diff = missing = 0
    for cap in sorted(os.listdir(g)):
        c = os.path.join(g, cap)
        if not os.path.isdir(c):
            continue
        cp, fu = os.path.join(c, 'copy'), os.path.join(c, 'fused')
        a = sorted(f for f in os.listdir(cp) if f.endswith('.png')) if os.path.isdir(cp) else []
        b = set(f for f in os.listdir(fu) if f.endswith('.png')) if os.path.isdir(fu) else set()
        for f in a:
            if f not in b:
                missing += 1
                print(f'MISSING {gpu} {cap} {f}')
            elif filecmp.cmp(os.path.join(cp, f), os.path.join(fu, f), shallow=False):
                same += 1
            else:
                diff += 1
                print(f'DIFF {gpu} {cap} {f}')
        missing += len(b - set(a))
        print(f'{gpu} {cap}: {len(a)} frames')
    total_diff += diff + missing
    print(f'{gpu}: same={same} diff={diff} missing={missing}')
sys.exit(1 if total_diff else 0)
