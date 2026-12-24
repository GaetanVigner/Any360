#!/usr/bin/env python3
"""The D3D runtime's GPU wait step in a title's generated code, and its Any360 binding (D3dGpuWaitStep,
any360/host/xdk_natives.h): found by the instructions every XDK build of it has, never by address.

Every wait of the D3D runtime for the GPU (BlockOnFence, BlockUntilIdle, room in the ring, a query) is a loop in
its caller around one function, the wait's step: r3 the wait's state (its first word the device), nonzero back while
the wait goes on. The step is recognised by its fixed points, register-agnostic, offsets and constants masked:

  - the device loaded from the state's first word (lwz D,0(S) with S = r3 or a copy of it);
  - the device's stop flag: lbz X,N(D), rlwinm. X,X,0,b,b, a branch to the return of 0;
  - the time: lwz T,256(r13) then lwz U,88(T), stored in the state;
  - the ring's read pointer: lwz P,N(D), lwz Q,0(P), compared with and stored to a word of the state;
  - the hang check: subf of the stored time, compared with a time-out (an immediate of milliseconds, or a word);
  - li r3,1 and li r3,0;
  - the pause: eight db16cyc in a count of 4 inside the step (the spin count in memory, in a register with addic.,
    or in ctr with the thread's priority lowered around it: cctpl / cctpm), or none (the 2005 runtime: its callers
    pause between two steps).
No lwarx / ldarx (a lock's spin is not a GPU wait), no indirect call, at most 80 instructions.

The binding keeps the step's own code (D3dGpuWaitStep runs it, then sleeps on the GPU's progress while it says the
wait goes on): it reads no device field, so every form binds the same way and no D3D layout is needed. The callers
that loop on it are listed, not bound.

Writes a C++ file:

  #include "any360/host/xdk_natives.h"
  ANY360_XDK_BIND(888E0A70, D3dGpuWaitStep)

or, for a guest DLL module's generated code (--module), the module's form (any360/host/module_imports.h):

  #include "any360/host/module_imports.h"
  ANY360_MODULE_XDK_BIND(888E0A70, D3dGpuWaitStep)

No step: a file with no binding. Two steps in one generated folder, or a step whose pause or callers do not fit one
of the forms: the tool stops (a binding is never guessed).

  python -I tools/xdk_d3d_wait.py --generated <title's generated folder> --out <file.cpp> [--json <file.json>]
      [--module] [--except <address>,...]
      [--sources <list file> --source-dir <dir>]   the title's own sources (tools/xdk_crt.py, bound_in): a step they
                                 bind is left to them, said on a line of the output and in the file

CMake: a title's executable has its step bound by any360_bind_xdk_crt (tools/xdk_crt.py calls recognise here); a
guest DLL module's copy by any360_bind_d3d_gpu_wait(<target> <generated folder> MODULE [EXCEPT <address>...])
(layer/host/rexglue/CMakeLists.txt), both at build time. Standard library only, Python 3.8.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?sub_([0-9A-F]{8})\)')
# Any function's definition, a guest function's or a register save helper's (__savevmx_98...): it ends the one before.
ANY_DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\(')
ASM = re.compile(r'^\s*// ([a-z].*?)\s*$')
LOAD = re.compile(r'^(lwz|lbz) (r\d+),(-?\d+)\((r\d+)\)$')
STORE = re.compile(r'^stw (r\d+),(-?\d+)\((r\d+)\)$')
MR = re.compile(r'^mr (r\d+),(r\d+)$')
TEST_BIT = re.compile(r'^rlwinm\. (r\d+),(r\d+),0,(\d+),(\d+)$')
SUBF = re.compile(r'^subf (r\d+),(r\d+),(r\d+)$')
CMPLWI = re.compile(r'^cmplwi (cr\d+),(r\d+),(\d+)$')
CMPLW = re.compile(r'^cmplw (cr\d+),(r\d+),(r\d+)$')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
BRANCH = re.compile(r'^b\w*\s+(?:cr\d+,)?0x([0-9a-f]{8})$')
CALL = re.compile(r'^bl 0x([0-9a-f]{8})$')
# Words a step's text has: the thread's block (the time) and the pause or the return of 1.
KEYS = ('256(r13)', 'li r3,1')
LONGEST = 80


class Unrecognised(Exception):
    pass


def functions(generated, keys=KEYS):
    """(address, [instruction text]) of each function of the generated sources whose text has every word of `keys`."""
    for path in sorted(Path(generated).glob('*.cpp')):
        if path.name.endswith(('_init.cpp', '_register.cpp')):
            continue
        address, body = None, []
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                if ANY_DEFINE.match(line):
                    if address is not None and all(k in ''.join(body) for k in keys):
                        yield address, body
                    m = DEFINE.match(line)
                    address, body = int(m.group(1), 16) if m else None, []
                    continue
                if address is None:
                    continue
                a = ASM.match(line)
                if a:
                    body.append(a.group(1))
        if address is not None and all(k in ''.join(body) for k in keys):
            yield address, body


def masked(address, body):
    """The instructions with branch targets inside the function as offsets, others as EXT, every number as #."""
    out = []
    for i, ins in enumerate(body):
        def target(t):
            to = int(t.group(1), 16)
            return 'L%+d' % (to - (address + 4 * i)) if 0 <= to - address < 4 * len(body) else 'EXT'
        ins = re.sub(r'0x([0-9a-f]{8})', target, ins)
        op, _, rest = ins.partition(' ')
        out.append((op + ' ' + re.sub(r'(?<![\w+-])-?\d+', '#', rest)).strip())
    return out


def digest(lines):
    return hashlib.sha256('\n'.join(lines).encode('ascii')).hexdigest()[:16]


def pause(body):
    """The step's pause: ('none'|'memory'|'addic'|'ctr', priority hint) or None for a pause of no known form."""
    n = sum(1 for i in body if i == 'db16cyc')
    if n == 0:
        return 'none', False
    if n != 8:
        return None
    first = body.index('db16cyc')
    if body[first:first + 8] != ['db16cyc'] * 8:
        return None
    before, after = body[max(0, first - 6):first], body[first + 8:first + 16]
    if not any(re.match(r'^li r\d+,4$', i) for i in before):
        return None
    priority = 'cctpl' in before and 'cctpm' in after
    if any(i.startswith('mtctr ') for i in before) and after and after[0].startswith('bdnz '):
        return 'ctr', priority
    if after and re.match(r'^addic\. (r\d+),\1,-1$', after[0]):
        return 'addic', priority
    if any(re.match(r'^stw r\d+,\d+\(r1\)$', i) for i in before) and \
            any(re.match(r'^addi (r\d+),\1,-1$', i) for i in after):
        return 'memory', priority
    return None


def step_form(address, body):
    """The form of a GPU wait step (a dict), or None when `body` is not one."""
    if len(body) > LONGEST or any(i.startswith(('lwarx', 'ldarx', 'stwcx', 'stdcx', 'bctrl', 'mtmsrd'))
                                  for i in body):
        return None
    state = {'r3'}
    device = None
    for i in body[:10]:
        m = MR.match(i)
        if m and m.group(2) in state:
            state.add(m.group(1))
            continue
        m = LOAD.match(i)
        if m and m.group(1) == 'lwz' and m.group(3) == '0' and m.group(4) in state:
            device = m.group(2)
    if device is None:
        return None
    stop = None
    for k, i in enumerate(body[:-2]):
        m = LOAD.match(i)
        t = TEST_BIT.match(body[k + 1])
        if m and m.group(1) == 'lbz' and m.group(4) == device and t and t.group(2) == m.group(2) and \
                t.group(3) == t.group(4) and body[k + 2].startswith('bne '):
            stop = (int(m.group(3)), 1 << (31 - int(t.group(3))))
            break
    if stop is None:
        return None
    thread = {m.group(2) for m in map(LOAD.match, body) if m and m.group(1) == 'lwz' and m.group(3) == '256' and
              m.group(4) == 'r13'}
    time = {m.group(2) for m in map(LOAD.match, body) if m and m.group(1) == 'lwz' and m.group(3) == '88' and
            m.group(4) in thread}
    if not time:
        return None
    stored = {}
    for m in map(STORE.match, body):
        if m and m.group(3) in state:
            stored.setdefault(int(m.group(2)), set()).add(m.group(1))
    time_slot = [off for off, regs in stored.items() if regs & time]
    if len(time_slot) != 1:
        return None
    time_slot = time_slot[0]
    rp_slot, read_pointer = ring_read(body, device, state, time_slot)
    if rp_slot is None:
        return None
    timeout = None
    for k, i in enumerate(body):
        m = SUBF.match(i)
        if not m or not (m.group(3) in time):
            continue
        for j in body[k + 1:k + 4]:
            c = CMPLWI.match(j)
            if c and c.group(2) == m.group(1):
                timeout = int(c.group(3))
                break
            c = CMPLW.match(j)
            if c and c.group(2) == m.group(1):
                timeout = 'word'
                break
        if timeout is not None:
            break
    if timeout is None or (isinstance(timeout, int) and not 500 <= timeout <= 60000):
        return None
    if 'li r3,1' not in body or 'li r3,0' not in body:
        return None
    p = pause(body)
    if p is None:
        return None
    calls = [int(m.group(1), 16) for m in map(CALL.match, body) if m]
    retries = any(body[k + 1] == 'cmpwi r3,0' for k, i in enumerate(body[:-1]) if CALL.match(i))
    norm = masked(address, body)
    return {'address': address, 'pause': p[0], 'priority': p[1], 'stop_flag': stop[0], 'stop_mask': stop[1],
            'read_pointer': read_pointer, 'state_read_pointer': rp_slot,
            'state_time': time_slot, 'timeout_ms': timeout, 'hang_retries': retries, 'calls': calls,
            'instructions': len(body), 'masked': digest(norm)}


def ring_read(body, device, state, time_slot):
    """The state's word the step keeps the ring's read pointer in, and the device's word pointing at it: walked in
    order (lwz P,N(D); lwz Q,0(P); stw Q,K(S), K not the time's word, K also read from the state). (None, None) when
    absent."""
    pointer, value = {}, {}
    found = None
    for i in body:
        m = LOAD.match(i)
        if m:
            reg, off, base = m.group(2), int(m.group(3)), m.group(4)
            got = pointer.get(base) if m.group(1) == 'lwz' and off == 0 else None
            pointer.pop(reg, None)
            value.pop(reg, None)
            if m.group(1) == 'lwz' and base == device and off != 0:
                pointer[reg] = off
            if got is not None:
                value[reg] = got
            continue
        m = STORE.match(i)
        if m and m.group(3) in state and int(m.group(2)) != time_slot and m.group(1) in value:
            found = (int(m.group(2)), value[m.group(1)])
            break
        dest = re.match(r'^[a-z.]+ (r\d+),', i)
        if dest and not i.startswith(('stw', 'stb', 'std', 'cmp')):
            pointer.pop(dest.group(1), None)
            value.pop(dest.group(1), None)
    if found is None:
        return None, None
    if not any(m and m.group(1) == 'lwz' and m.group(4) in state and int(m.group(3)) == found[0]
               for m in map(LOAD.match, body)):
        return None, None
    return found


def variant(form):
    """A short name of the step's build: its pause, the priority hint, its time-out, whether a hang retries."""
    t = 'word' if form['timeout_ms'] == 'word' else '%dms' % form['timeout_ms']
    return '%s%s-%s%s' % ('pause-' + form['pause'] if form['pause'] != 'none' else 'caller-pause',
                          '+priority' if form['priority'] else '', t, '-retry' if form['hang_retries'] else '')


def loops_on(address, body, target):
    """Whether `body` (the function at `address`) calls `target` inside a loop: a later branch back to the call or
    before it. Also its db16cyc count."""
    call = 'bl 0x%08x' % target
    sites = [k for k, i in enumerate(body) if i == call]
    if not sites:
        return None
    in_loop = False
    for k, i in enumerate(body):
        m = BRANCH.match(i)
        if not m or i.startswith('bl '):
            continue
        to = (int(m.group(1), 16) - address) // 4
        if any(to <= s < k for s in sites):
            in_loop = True
    return {'address': address, 'calls': len(sites), 'loop': in_loop,
            'pauses': sum(1 for i in body if i == 'db16cyc'), 'instructions': len(body)}


def recognise(generated):
    """The steps of the generated code (forms) and, for each, its callers."""
    steps = []
    for address, body in functions(generated):
        form = step_form(address, body)
        if form:
            steps.append(form)
    if len(steps) > 1:
        raise Unrecognised('%d GPU wait steps (%s): one runtime is linked once' %
                           (len(steps), ', '.join('0x%08X' % s['address'] for s in steps)))
    if not steps:
        return None, []
    step = steps[0]
    key = 'bl 0x%08x' % step['address']
    callers = []
    for address, body in functions(generated, (key,)):
        c = loops_on(address, body, step['address'])
        if c:
            callers.append(c)
    callers.sort(key=lambda c: c['address'])
    if step['pause'] == 'none' and not any(c['loop'] and c['pauses'] for c in callers):
        raise Unrecognised('0x%08X has no pause and no caller pauses between two steps: no form of the wait'
                           % step['address'])
    if not any(c['loop'] for c in callers):
        raise Unrecognised('0x%08X: no caller loops on it' % step['address'])
    return step, callers


def render(step, callers, module, excluded, left=()):
    lines = ['// Generated by tools/xdk_d3d_wait.py from the title\'s generated code: the D3D runtime\'s GPU wait step',
             '// bound on Any360\'s D3dGpuWaitStep (any360/host/xdk_natives.h). Do not edit.']
    if step is None:
        lines.append('// No GPU wait step in this code: nothing bound.')
        return '\n'.join(lines) + '\n'
    lines.append('// Step 0x%08X: %s, %d instructions; the device\'s stop flag +%d, read pointer +%s.' % (
        step['address'], variant(step), step['instructions'], step['stop_flag'], step['read_pointer']))
    looping = [c for c in callers if c['loop']]
    lines.append('// Callers looping on it: %s.' % ', '.join('0x%08X' % c['address'] for c in looping))
    others = [c for c in callers if not c['loop']]
    if others:
        lines.append('// Callers calling it once: %s.' % ', '.join('0x%08X' % c['address'] for c in others))
    if step['address'] in excluded:
        lines.append('// Left out (--except): the title binds it itself.')
        return '\n'.join(lines) + '\n'
    if step['address'] in left:
        lines.append('// Left to the title, whose own sources bind it.')
        return '\n'.join(lines) + '\n'
    if module:
        lines += ['#include "any360/host/module_imports.h"', '',
                  'ANY360_MODULE_XDK_BIND(%08X, D3dGpuWaitStep)' % step['address']]
    else:
        lines += ['#include "any360/host/xdk_natives.h"', '', 'ANY360_XDK_BIND(%08X, D3dGpuWaitStep)' % step['address']]
    return '\n'.join(lines) + '\n'


def report(step, callers):
    if step is None:
        return {'step': None, 'callers': []}
    s = dict(step)
    s['address'] = '0x%08X' % s['address']
    s['calls'] = ['0x%08X' % a for a in s['calls']]
    s['variant'] = variant(step)
    return {'step': s, 'callers': [dict(c, address='0x%08X' % c['address']) for c in callers]}


def main(argv=None):
    # Here, not above: xdk_crt.py itself loads this file for the step of a title's executable.
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import xdk_crt
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--generated', required=True)
    p.add_argument('--out')
    p.add_argument('--json')
    p.add_argument('--module', action='store_true')
    p.add_argument('--except', dest='excluded', default='')
    xdk_crt.source_options(p)
    args = p.parse_args(argv)
    excluded = {int(a, 16) for a in args.excluded.replace(';', ',').split(',') if a.strip()}
    try:
        step, callers = recognise(args.generated)
    except Unrecognised as e:
        print('xdk_d3d_wait: ' + str(e), file=sys.stderr)
        return 1
    found = [('the GPU wait step', step['address'])] if step and step['address'] not in excluded else []
    left = xdk_crt.left_to_title('xdk_d3d_wait', found, args)
    if args.out:
        text = render(step, callers, args.module, excluded, left)
        out = Path(args.out)
        if not out.exists() or out.read_text(encoding='utf-8') != text:
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text(text, encoding='utf-8')
    if args.json:
        Path(args.json).write_text(json.dumps(report(step, callers), indent=1) + '\n', encoding='utf-8')
    if step is None:
        print('xdk_d3d_wait: no GPU wait step')
    else:
        print('xdk_d3d_wait: step 0x%08X (%s), %d callers looping on it%s' % (
            step['address'], variant(step), sum(1 for c in callers if c['loop']),
            ' (left out: --except)' if step['address'] in excluded else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
