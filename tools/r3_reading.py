"""Who reads the r3 a function leaves, when its result is elsewhere (pow's is in f1) or it has none: every direct call
to it in a title's generated code is followed from the instruction after it, into the callees r3 would be an argument
of, and up through the functions that return with that r3 still in place (wrappers).

  reading(folder, addresses, by_hand) -> {address: (sentence, [what stops it])}

The list is empty when no instruction reads it: the sentence then says what was followed. What stops it: an
instruction that reads r3, a jump or a call through a register that is not followed, a wrapper with no direct caller
(called through a pointer) that returns a value of its own in r3 on some path; `by_hand` {wrapper: reason} answers the
last kind. Calls to the function itself through a pointer are not followed.

A caller that reads below its r1 after the call, before it moves r1, stops it too: the bytes the function's frame left
are there."""

import collections
import re
from pathlib import Path

import xdk_crt

LABEL = re.compile(r'^loc_([0-9A-F]{8}):')
RETURN_ADDRESS = re.compile(r'^\s*ctx\.lr = 0x([0-9A-F]{8});')
CASE = re.compile(r'^\s*goto loc_([0-9A-F]{8});')
BRANCH = re.compile(r'^b(\w*)[+-]? (?:[\w*+]+,)?0x([0-9a-f]{8})')
BELOW_R1 = re.compile(r'^(?:l\w+ .*-\d+\(r1\)|addi r\d+,r1,-\d+$)')
MOVES_R1 = re.compile(r'^(?:addi r1,|mr r1,|lwz r1,|stwu r1,|stwux r1,)')
READS_ONLY = re.compile(r'^(st|cmp|mt|dcb|icb|tw|td)')
RETURNS_IF = re.compile(r'^b(\w\w|dn?z\w*)lr$')


def functions(folder):
    """(address, [(address of the instruction, instruction, save or restore helper, cases of its jump table)]): the
    addresses from the labels and the return addresses, since a jump table may stand in the middle of the code."""
    for path in sorted(Path(folder).glob('*.cpp')):
        if path.name.endswith(('_init.cpp', '_register.cpp')):
            continue
        address, body, at, cases = None, [], 0, False
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                if xdk_crt.ANY_DEFINE.match(line):
                    if address is not None:
                        yield address, body
                    m = xdk_crt.DEFINE.match(line)
                    address, body, cases = int(m.group(1), 16) if m else None, [], False
                    at = address
                    continue
                if address is None:
                    continue
                m = LABEL.match(line)
                if m:
                    at, cases = int(m.group(1), 16), False
                    continue
                m = xdk_crt.ASM.match(line)
                if m:
                    body.append([at, m.group(1), '', []])
                    at, cases = at + 4, False
                    continue
                if not body:
                    continue
                m = RETURN_ADDRESS.match(line)
                if m:
                    at = int(m.group(1), 16)
                    continue
                if line.lstrip().startswith('switch'):
                    cases = True
                m = CASE.match(line)
                if m and cases:
                    body[-1][3].append(int(m.group(1), 16))
                    continue
                m = xdk_crt.HELPER.search(line)
                if m and not body[-1][2] and body[-1][1].startswith(('bl ', 'b ')):
                    body[-1][2] = m.group(1)
        if address is not None:
            yield address, body


def reads_writes(ins):
    op, _, rest = ins.partition(' ')
    n = len(re.findall(r'\br3\b', rest))
    if not n:
        return False, False
    if READS_ONLY.match(op):
        return True, False
    first = re.match(r'^r3\b', rest) is not None
    if op.startswith(('rlwimi', 'rldimi')):
        return True, True
    return n > 1 or not first, first


class Code:
    def __init__(self, folder):
        self.text, self.callers = {}, collections.defaultdict(set)
        for address, body in functions(folder):
            own = {b[0] for b in body}
            for _, ins, helper, _ in body:
                m = BRANCH.match(ins)
                if m and not helper and (m.group(1) == 'l' or int(m.group(2), 16) not in own):
                    self.callers[int(m.group(2), 16)].add(address)
            self.text[address] = '\n'.join('%X|%s|%s|%s' % (at, ins, helper, ','.join('%X' % c for c in cases))
                                           for at, ins, helper, cases in body)
        self.entry = {}
        self.changed = False

    def body(self, address):
        out = []
        for line in self.text[address].split('\n'):
            at, ins, helper, cases = line.split('|')
            out.append((int(at, 16), ins, helper, [int(c, 16) for c in cases.split(',') if c]))
        return out

    def walk(self, address, start):
        """What becomes of r3 from the instruction numbered `start` on: 'returned' and the instructions that stop it."""
        body = self.body(address)
        index = {b[0]: i for i, b in enumerate(body)}
        out, seen, todo = set(), set(), [start]
        while todo:
            i = todo.pop()
            if i in seen:
                continue
            seen.add(i)
            if i >= len(body):
                out.add('the end of sub_%08X without a return' % address)
                continue
            at, ins, helper, cases = body[i]
            if helper:
                if ins.startswith('b '):
                    out.add('returned')
                else:
                    todo.append(i + 1)
                continue
            op = ins.split(' ')[0].rstrip('+-')
            stop = '%08X %s' % (at, ins.strip())
            if not op.startswith('b'):
                reads, writes = reads_writes(ins)
                if reads:
                    out.add(stop)
                elif not writes:
                    todo.append(i + 1)
            elif op == 'blr':
                out.add('returned')
            elif RETURNS_IF.match(op):
                out.add('returned')
                todo.append(i + 1)
            elif op == 'bctr' and cases and all(c in index for c in cases):
                todo += [index[c] for c in cases]
            else:
                m = BRANCH.match(ins)
                if not m or op.startswith('bc'):
                    out.add(stop)
                    continue
                to = int(m.group(2), 16)
                if op == 'bl':
                    left = self.left(to)
                    out |= left - {'returned'}
                    if 'returned' in left:
                        todo.append(i + 1)
                    continue
                if op != 'b':
                    todo.append(i + 1)
                if to in index:
                    todo.append(index[to])
                else:
                    out |= self.left(to)
        return out

    def left(self, address):
        """walk() from a function's entry. `entry` grows until settle() finds nothing more (functions that call each
        other)."""
        if address not in self.text:
            return {'%08X, not in the generated code' % address}
        if address not in self.entry:
            self.entry[address] = set()
            self.changed = True
            self.entry[address] = self.walk(address, 0)
        return self.entry[address]

    def settle(self, address, start):
        self.changed = False
        out = self.walk(address, start)
        while self.changed:
            self.changed = False
            for known in list(self.entry):
                more = self.walk(known, 0)
                if more != self.entry[known]:
                    self.entry[known], self.changed = more, True
            out = self.walk(address, start)
        return out

    def below(self, address, start):
        """The first read below r1 from the instruction numbered `start` on, before r1 moves or the function returns."""
        body = self.body(address)
        index = {b[0]: i for i, b in enumerate(body)}
        seen, todo = set(), [start]
        while todo:
            i = todo.pop()
            if i in seen or i >= len(body):
                continue
            seen.add(i)
            at, ins, helper, cases = body[i]
            ins = ins.strip()
            op = ins.split(' ')[0].rstrip('+-')
            if BELOW_R1.match(ins):
                return '%08X %s' % (at, ins)
            if MOVES_R1.match(ins) or op == 'blr' or (helper and op == 'b'):
                continue
            if op == 'bctr':
                todo += [index[c] for c in cases if c in index]
                continue
            if op != 'b':
                todo.append(i + 1)
            m = BRANCH.match(ins)
            if m and op != 'bl' and int(m.group(2), 16) in index:
                todo.append(index[int(m.group(2), 16)])
        return None

    def returns_a_value(self, address):
        """The writes of r3 that reach a return with no call and no read of r3 after them."""
        body = self.body(address)
        index = {b[0]: i for i, b in enumerate(body)}
        found = []
        for n, (at, ins, _, _) in enumerate(body):
            if ins.startswith('b') or not reads_writes(ins)[1]:
                continue
            seen, todo = set(), [n + 1]
            while todo:
                i = todo.pop()
                if i in seen or i >= len(body):
                    continue
                seen.add(i)
                _, other, helper, cases = body[i]
                op = other.split(' ')[0].rstrip('+-')
                if (helper and op == 'b') or op == 'blr' or (not helper and RETURNS_IF.match(op)):
                    found.append('%08X %s' % (at, ins.strip()))
                    break
                if helper:
                    todo.append(i + 1)
                elif op == 'bctr':
                    todo += [index[c] for c in cases if c in index]
                elif op.startswith('b'):
                    m = BRANCH.match(other)
                    if not m or op == 'bl':
                        continue
                    if op != 'b':
                        todo.append(i + 1)
                    if int(m.group(2), 16) in index:
                        todo.append(index[int(m.group(2), 16)])
                elif not any(reads_writes(other)):
                    todo.append(i + 1)
        return found

    def reading(self, target, by_hand):
        stops, calls, wrappers, pointed, queue = [], 0, set(), [], [target]
        done = set()
        while queue:
            function = queue.pop()
            if function in done:
                continue
            done.add(function)
            callers = sorted(self.callers.get(function, ()))
            if function != target:
                wrappers.add(function)
                if not callers:
                    pointed.append(function)
            for caller in callers:
                for i, (at, ins, helper, _) in enumerate(self.body(caller)):
                    m = BRANCH.match(ins)
                    if not m or helper or int(m.group(2), 16) != function:
                        continue
                    calls += function == target
                    after = self.settle(caller, i + 1) if m.group(1) == 'l' else {'returned'}
                    low = self.below(caller, i + 1) if m.group(1) == 'l' else None
                    if low:
                        stops.append('%s, below r1 after the call at %08X' % (low, at))
                    stops += ['%s, after the call at %08X' % (s, at) for s in sorted(after - {'returned'})]
                    if 'returned' in after:
                        queue.append(caller)
        hand = 0
        for function in sorted(pointed):
            values = self.returns_a_value(function)
            if values and function in by_hand:
                hand += 1
            elif values:
                stops.append('sub_%08X, called through a pointer, returns a value in r3: %s' % (function, values[0]))
        sentence = 'the result is not in r3; %d calls and %d functions that return after them followed, none reads it or the bytes below r1' % (
            calls, len(wrappers))
        if pointed:
            sentence += '; %d of those have no direct caller and return no value in r3' % len(pointed)
        if hand:
            sentence += ' (%d by hand, titles/<title>/own_code.json)' % hand
        if not calls:
            stops.append('no direct call')
        return sentence, stops


def reading(folder, addresses, by_hand=None):
    code = Code(folder)
    return {a: code.reading(a, by_hand or {}) for a in addresses if a in code.text}
