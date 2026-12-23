"""Which volatile registers left by a call can be read afterwards (forward dataflow over ReXGlue's recompiled C++).

regflow.py <generated dir> <function> <callee>...
For every call in <function> to one of the <callee>s: every volatile register is "dirty" after the call; the code that
follows is walked (labels, gotos, switches, calls into other functions with the dirty set, returns into every caller
of the function) and every statement that reads a dirty register before something writes it is reported.
"""
import re
import sys
from pathlib import Path

# What 82B8C1C8, 82B8D010 and the functions they call with the level tables made write (82B8BEA0's other path and
# the vector growths excluded: the native declines those calls).
WRITTEN = {'r0', 'r3', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'r11', 'r12', 'cr0', 'cr6', 'ctr', 'lr', 'xer_ca'}
VOLATILE_ALL = ({'r0'} | {f'r{i}' for i in range(3, 13)} | {f'cr{i}' for i in (0, 1, 5, 6, 7)} |
            {'ctr', 'xer_ca', 'xer_so', 'fpscr', 'lr'} | {f'f{i}' for i in range(0, 14)} |
            {f'v{i}' for i in range(0, 20)} | {f'v{i}' for i in range(32, 128)})

TOKEN = re.compile(r'ctx\.(r\d+|f\d+|v\d+|cr\d|ctr|xer|fpscr|lr)(\.\w+)?')
FUNC = re.compile(r'^DEFINE_REX_FUNC\((sub_[0-9A-F]+)\)')
LABEL = re.compile(r'^(loc_[0-9A-F]+):')
GOTO = re.compile(r'goto (loc_[0-9A-F]+);')
CALL = re.compile(r'^\s*(sub_[0-9A-F]+|__\w+)\(ctx, base\);')


class Funcs:
    """Function bodies read on demand: an index of where each starts, and who calls whom."""
    def __init__(self, generated):
        self.where, self.cache = {}, {}
        callers = {}
        for path in sorted(Path(generated).glob('*.cpp')):
            name = None
            with open(path, 'rb') as f:
                offset = 0
                for raw in f:
                    if raw.startswith(b'DEFINE_REX_FUNC('):
                        name = raw[16:raw.index(b')')].decode()
                        self.where[name] = (path, offset)
                    elif name and b'(ctx, base);' in raw:
                        c = CALL.match(raw.decode('utf-8', 'replace').strip())
                        if c and c.group(1).startswith('sub_'):
                            callers.setdefault(c.group(1), set()).add(name)
                    offset += len(raw)
        self.callers = callers

    def __contains__(self, name):
        return name in self.where

    def __getitem__(self, name):
        if name not in self.cache:
            path, offset = self.where[name]
            body = []
            with open(path, 'rb') as f:
                f.seek(offset)
                f.readline()
                for raw in f:
                    line = raw.decode('utf-8', 'replace')
                    if FUNC.match(line) or line.rstrip('\r\n') == '}':
                        break
                    s = line.strip()
                    if s and not s.startswith('//'):
                        body.append(s)
            self.cache[name] = body
        return self.cache[name]


def load(generated):
    funcs = Funcs(generated)
    return funcs, funcs.callers


def tokens(text):
    out = set()
    for reg, field in TOKEN.findall(text):
        if reg == 'xer':
            out.add('xer_ca' if field == '.ca' else 'xer_so')
        else:
            out.add(reg)
    return out


def effects(s):
    """(reads, writes) of a statement."""
    if s.startswith('if (') and 'goto' in s:
        return tokens(s[:s.index('goto')]), set()
    m = re.match(r'^ctx\.(cr\d)\.compare', s)
    if m:
        return tokens(s[s.index('('):]) - {m.group(1)}, {m.group(1)}
    m = re.match(r'^ctx\.(\w+)(\.\w+)?(\.\w+)? = (.*);$', s)
    if m:
        reg, field = m.group(1), m.group(2)
        written = {'xer_ca' if field == '.ca' else 'xer_so'} if reg == 'xer' else {reg}
        reads = tokens(m.group(4))
        if m.group(3) or (field and field not in ('.u64', '.s64', '.u32', '.s32', '.f64', '.u8', '.u16')):
            reads |= written  # a partial write keeps the rest
            if reg in ('xer',):
                reads -= written
        return reads, written
    return tokens(s), set()


class Walk:
    def __init__(self, funcs, callers):
        self.funcs, self.callers = funcs, callers
        self.fixed_func, self.fixed_case = None, None
        self.found = []
        self.memo = {}

    def run(self, func, start, dirty, path):
        """Walks func from statement index start; returns the dirty set at its returns."""
        body = self.funcs[func]
        labels = {LABEL.match(s).group(1): i for i, s in enumerate(body) if LABEL.match(s)}
        state = {start: frozenset(dirty)}
        work = [start]
        exit_dirty = set()
        while work:
            i = work.pop()
            d = set(state[i])
            nexts = []
            while True:
                if i >= len(body):
                    exit_dirty |= d
                    break
                s = body[i]
                if LABEL.match(s) or s.startswith('case ') or s.startswith('default:') or s in ('{', '}'):
                    i += 1
                    continue
                if s.startswith('switch ('):
                    reads = tokens(s)
                    self.note(func, i, s, reads & d, path)
                    nexts += self.cases(func, body, labels, i)
                    break
                if s == 'return;':
                    exit_dirty |= d
                    break
                c = CALL.match(s)
                if c:
                    name = c.group(1)
                    if name.startswith('sub_') and name in self.funcs:
                        if d:
                            d = set(self.enter(name, d, path + [f'{func}+{i}']))
                    elif name.startswith('__restgpr') or name.startswith('__savegpr'):
                        pass
                    else:
                        self.note(func, i, s, d, path, 'unknown call')
                    i += 1
                    continue
                if 'PPC_CALL_INDIRECT' in s or 'CALL_INDIRECT' in s:
                    self.note(func, i, s, d, path, 'indirect call')
                    d = set()
                    i += 1
                    continue
                g = GOTO.search(s)
                if s.startswith('goto '):
                    nexts.append(labels[g.group(1)])
                    break
                reads, writes = effects(s)
                self.note(func, i, s, reads & d, path)
                d -= writes
                if s.startswith('if (') and g:
                    nexts.append(labels[g.group(1)])
                if not d:
                    break
                i += 1
            for n in nexts:
                old = state.get(n)
                new = frozenset(set(old or ()) | d)
                if old is None or new != old:
                    state[n] = new
                    work.append(n)
        return exit_dirty

    def cases(self, func, body, labels, i):
        out, j, case = [], i + 1, None
        fixed = func == self.fixed_func and ('ctx.r5.' in body[i] or any('+ 308)' in t for t in body[max(0, i - 8):i]))
        while not body[j].startswith('}'):
            if body[j].startswith('case '):
                case = int(body[j][5:].rstrip(':'))
            g = GOTO.search(body[j])
            if g and (not fixed or self.fixed_case is None or case == self.fixed_case):
                out.append(labels[g.group(1)])
            j += 1
        return out

    def reach(self, func):
        body = self.funcs[func]
        labels = {LABEL.match(s).group(1): i for i, s in enumerate(body) if LABEL.match(s)}
        seen, work = set(), [0]
        while work:
            i = work.pop()
            while i < len(body) and i not in seen:
                seen.add(i)
                s = body[i]
                if s.startswith('switch ('):
                    work += self.cases(func, body, labels, i)
                    break
                if s == 'return;':
                    break
                g = GOTO.search(s)
                if s.startswith('goto '):
                    work.append(labels[g.group(1)])
                    break
                if s.startswith('if (') and g:
                    work.append(labels[g.group(1)])
                i += 1
        return seen

    def enter(self, func, dirty, path):
        key = (func, frozenset(dirty))
        if key not in self.memo:
            self.memo[key] = set(dirty)  # recursion guard
            self.memo[key] = self.run(func, 0, dirty, path)
        return self.memo[key]

    def note(self, func, i, s, regs, path, why='read'):
        if regs:
            self.found.append((func, i, s, sorted(regs), why, ' > '.join(path)))


def main():
    generated, function, callees = sys.argv[1], sys.argv[2], set(sys.argv[3:])
    funcs, callers = load(generated)
    walk = Walk(funcs, callers)
    body = funcs[function]
    sites = [i for i, s in enumerate(body) if CALL.match(s) and CALL.match(s).group(1) in callees]
    print(f'{function}: {len(body)} statements, calls to {sorted(callees)} at {sites}')
    returns = set()
    # The function's switches all dispatch on its format argument (r5 at entry, kept at r1 + 308 and never
    # rewritten): one format a run, only the calls that format reaches.
    walk.fixed_func = function
    for case in list(range(13)) + [None]:
        walk.fixed_case = case
        reached = walk.reach(function)
        live = [i for i in sites if i in reached]
        before = len(walk.found)
        for i in live:
            returns |= walk.run(function, i + 1, WRITTEN, [f'{function}+{i} format {case}'])
        print(f'format {case}: calls reached {live}, {len(walk.found) - before} reads')
    walk.fixed_func = None
    print(f'dirty at {function}\'s returns: {sorted(returns)}')
    pending = [(function, returns)]
    seen = set()
    while pending:
        func, dirty = pending.pop()
        if not dirty or func in seen:
            continue
        seen.add(func)
        for caller in sorted(walk.callers.get(func, ())):
            cbody = funcs[caller]
            for i, s in enumerate(cbody):
                c = CALL.match(s)
                if c and c.group(1) == func:
                    out = walk.run(caller, i + 1, dirty, [f'{caller}+{i} (return from {func})'])
                    print(f'  into {caller} after its call at {i}: dirty at its returns {sorted(out)}')
                    pending.append((caller, out))
    print(f'{len(walk.found)} reads of a register left by the calls:')
    for f in walk.found:
        print('  ', f)


if __name__ == '__main__':
    main()
