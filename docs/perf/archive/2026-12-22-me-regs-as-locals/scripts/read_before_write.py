import re, sys, glob, collections
# For each generated function, reports localized registers (ctr, xer, crN) whose first use is a read.
func_re = re.compile(r'^DEFINE_REX_FUNC\((\w+)\)')
regs = ['ctr', 'xer'] + ['cr%d' % i for i in range(8)]
write_pat = {r: re.compile(r'(?<![\w.])%s(\.\w+)*\s*=(?!=)|(?<![\w.])%s\.compare|(?<![\w.])%s\.set' % (r, r, r)) for r in regs}
use_pat = {r: re.compile(r'(?<![\w.])%s\b' % r) for r in regs}
hits = collections.Counter(); examples = collections.defaultdict(list)
for path in sorted(glob.glob(sys.argv[1] + '/*recomp*.cpp')):
    name = None; state = {}
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = func_re.match(line)
            if m:
                name = m.group(1); state = {}; continue
            if name is None or line.lstrip().startswith('//') or line.lstrip().startswith('PPC'):
                continue
            for r in regs:
                if r in state or not use_pat[r].search(line):
                    continue
                if write_pat[r].search(line) and not re.search(r'=.*(?<![\w.])%s\b' % r, line.split('=', 1)[1] if '=' in line else ''):
                    state[r] = 'w'
                else:
                    state[r] = 'r'; hits[r] += 1
                    if len(examples[r]) < 4: examples[r].append((name, line.strip()[:120]))
for r in regs:
    print(r, hits[r], examples[r])
