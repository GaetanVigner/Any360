import itertools, pathlib, re, statistics
base = pathlib.Path(__file__).parent
runs = {}
for p in sorted((base / 'runs').glob('o*-*.txt')):
    m = re.match(r'(on|off)-(.+)-(NVIDIA|Radeon)-(read|kept|before|after)-(\d+)\.txt$', p.name)
    t = p.read_bytes().decode('utf-8', 'replace')
    kicks = float(re.findall(r'ms running the kicks \(([\d.]+) ms a frame', t)[-1])
    card = float(re.findall(r'GPU ([\d.]+) ms a frame running batches', t)[-1])
    runs.setdefault(m.groups()[:4], {})[int(m.group(5))] = (kicks, card)

def rank_test(x, y):
    """Exact two-sided Mann-Whitney: the share of splits of the values whose rank sum is as far from its mean."""
    values = sorted(x + y)
    rank = {v: statistics.mean(i + 1 for i, w in enumerate(values) if w == v) for v in values}
    ranks = [rank[v] for v in x + y]
    mean = sum(ranks) * len(x) / len(ranks)
    seen = abs(sum(ranks[:len(x)]) - mean)
    splits = [abs(sum(c) - mean) for c in itertools.combinations(ranks, len(x))]
    return sum(s >= seen - 1e-9 for s in splits) / len(splits)

out = ['| run | capture | card | runs | medians | change | p |', '|---|---|---|---|---|---|---|']
for kind, capture, card in sorted({k[:3] for k in runs}):
    sides = ('before', 'after') if kind == 'off' else ('read', 'kept')
    v = [runs[(kind, capture, card, s)] for s in sides]
    assert all(len(r) == 8 for r in v)
    fast = capture.startswith('TDU') and card == 'NVIDIA'
    x, y = ([k for k, g in r.values() if not fast or g < 6] for r in v)
    pairs = ''
    if not fast:
        pairs = ', higher in %d of 8 pairs' % sum(v[1][n][0] > v[0][n][0] for n in v[0])
    else:
        pairs = ', fast mode only (slow runs left out: %d and %d)' % (8 - len(x), 8 - len(y))
    a, b = statistics.median(x), statistics.median(y)
    out.append('| %s | %s | %s | %d/%d%s | %.2f / %.2f | %+.1f%% | %.3f |' % (kind, capture, card, len(x), len(y), pairs, a, b, 100 * (b - a) / a, rank_test(x, y)))
print('\n'.join(out))
