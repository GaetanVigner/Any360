import re, sys, pathlib, collections

CALL = re.compile(r'REX_CALL_INDIRECT_FUNC\(([^)]*)\)')
MTCTR = re.compile(r'ctx\.ctr\.u64 = (.*);')


def scan(root):
    kinds = collections.Counter()
    sources = collections.Counter()
    files = sorted(pathlib.Path(root).rglob('*recomp*.cpp')) or sorted(pathlib.Path(root).rglob('*.cpp'))
    for f in files:
        lines = f.read_text(errors='replace').splitlines()
        for i, line in enumerate(lines):
            m = CALL.search(line)
            if not m:
                continue
            arg = m.group(1)
            nxt = lines[i + 1].strip() if i + 1 < len(lines) else ''
            prev = line.strip()
            if 'old_lr' in arg:
                kind = 'blrl'
            elif prev.startswith('if') or lines[i - 1].strip().startswith('if'):
                kind = 'conditional'
            elif nxt == 'return;':
                kind = 'tail bctr'
            else:
                kind = 'bctrl'
            kinds[kind] += 1
            src = 'none in function'
            for j in range(i - 1, max(i - 400, -1), -1):
                t = lines[j]
                if t.startswith('PPC_FUNC_IMPL') or t.startswith('PPC_FUNC('):
                    break
                if re.match(r'^loc_[0-9A-F]+:', t.strip()):
                    src = 'label between'
                    break
                mm = MTCTR.search(t)
                if mm:
                    v = mm.group(1)
                    reg = re.fullmatch(r'ctx\.(r\d+)\.u64', v)
                    if reg:
                        r = reg.group(1)
                        src = 'register'
                        for k in range(j - 1, max(j - 60, -1), -1):
                            u = lines[k]
                            if re.match(r'^loc_[0-9A-F]+:', u.strip()) or u.startswith('PPC_FUNC'):
                                break
                            if re.search(rf'ctx\.{r}\.[us]64 = ', u):
                                rhs = u.split('=', 1)[1]
                                if 'PPC_LOAD' in rhs:
                                    src = 'loaded from memory'
                                elif re.fullmatch(r'\s*-?\d+\s*;|\s*0x[0-9A-Fa-f]+\s*;', rhs) or re.search(rf'ctx\.{r}\.s64 \+ -?\d+', rhs):
                                    src = 'constant'
                                else:
                                    src = 'computed'
                                break
                    else:
                        src = 'other'
                    break
            sources[(kind, src)] += 1
    return kinds, sources


for root in sys.argv[1:]:
    kinds, sources = scan(root)
    print(root, dict(kinds), sum(kinds.values()))
    for (k, s), n in sorted(sources.items(), key=lambda x: -x[1]):
        print(f'  {k:12} {s:20} {n}')
