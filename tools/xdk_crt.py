#!/usr/bin/env python3
"""The C runtime functions of a title's generated code that Any360 has natives for, and their bindings
(any360/host/xdk_natives.h): found by their instructions, never by address.

Each known build of a function is a signature in tools/xdk_crt_signatures.json: the SHA-256 of its instructions
normalized (branch targets inside the function as offsets, others as EXT, the values lis / addi build as #, the ABI's
register save and restore helpers by name), with what its native needs to know about that build (where the strtol
core finds its arguments). A function of the generated code whose first instructions are a known build closed on
themselves (none of their branches leaves them, the last does not fall through: the recompiler merged the build with
the code after it) is that build. A build merged that way whose native would run at once is only reported, unless
--merged is given (GATED). From the matched body the tool reads the rest: the static locale and the class bits of a
character class function (isdigit, isalpha, isspace...), the word holding the current locale of a strtol core, the
first register its __savegprlr_N keeps. Entries that only move arguments and constants before a tail branch to a
bound strtol core or to another such entry (strtol, atoi, _atoi64, _strtoi64...) are bound too, with their arguments
worked out through the moves.

Writes a C++ file of bindings:

  static const ::any360::xdk::CrtCtypeBuild kCtype_82ABF4B8{0x82BA43E8, 0x4};
  ANY360_XDK_BIND_WITH(82ABF4B8, CrtCtypeNative, &kCtype_82ABF4B8)
  ANY360_XDK_BIND(82AB5EC8, CrtFloorNative)

The natives run only with --any360_xdk_unchecked=true until their in-game check (--any360_xdk_verify=true) is done.

  python -I tools/xdk_crt.py --generated <title's generated folder> --out <file.cpp> [--json <file.json>]
      [--except <address>,...]   functions the title still binds to a copy of its own, left out until it drops it
      [--sources <list file> --source-dir <dir>]   the title's own sources (one path a line, relative to the dir):
                                 a function they already bind (ANY360_XDK_BIND, <TITLE>_BIND, REX_HOOK..., an
                                 extern "C" sub_<address>) is left out, so the two never define the same symbol
      [--merged]                 binds them
      [--module]                 a guest DLL module's generated code: the D3D GPU wait step is left to
                                 any360_bind_d3d_gpu_wait(... MODULE), which binds it there
  python -I tools/xdk_crt.py --generated <folder> --learn <kind>=<address>[:<option>=<value>,...] ...
      prints the signature of a build read by hand, to add to tools/xdk_crt_signatures.json

CMake: any360_bind_xdk_crt(<target> <generated folder> [MODULE]) (layer/host/rexglue/CMakeLists.txt) runs it at build
time.
Standard library only, Python 3.8.
"""
import argparse
import hashlib
import importlib.util
import json
import re
import sys
from pathlib import Path

SIGNATURES = Path(__file__).resolve().parent / 'xdk_crt_signatures.json'
DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?sub_([0-9A-F]{8})\)')
ASM = re.compile(r'^\s*// ([a-z].*?)\s*$')
HELPER = re.compile(r'\b(__(?:save|rest)(?:gpr|fpr|vmx)\w*?_\d+)\(ctx, base\)')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ADDI = re.compile(r'^addi (r\d+),(r\d+),(-?\d+)$')
# What the natives of each kind are bound with (any360/host/xdk_natives.h).
HANDLERS = {'floor': 'CrtFloorNative', 'ceil': 'CrtCeilNative', 'uint64_to_double': 'CrtUint64ToDoubleNative',
            'memcpy_s': 'CrtMemcpySNative', 'memmove_s': 'CrtMemmoveSNative', '_wcsicmp': 'CrtWcsicmpNative',
            '_wcsicmp_unchecked': 'CrtWcsicmpUncheckedNative',
            'memcpy': 'CrtMemcpy', 'copy_forward': 'CrtCopyForward', 'memset': 'CrtMemset', 'memmove': 'CrtMemmove',
            '_stricmp': 'CrtStricmp', 'strncmp': 'CrtStrncmp', 'strstr': 'CrtStrstr',
            'strlen_words': 'CrtStrlenWordsNative', 'wcschr': 'CrtWcschrNative', 'wcsstr': 'CrtWcsstrNative',
            'd3d_wait_step': 'D3dGpuWaitStep'}
# The kinds whose natives run only with --any360_xdk_unchecked=true (any360/host/xdk_natives.h), the only kinds a
# merged build (closed_prefix) is bound as.
GATED = {'floor', 'ceil', 'uint64_to_double', 'memcpy_s', 'memmove_s', 'strlen_words', 'wcschr', 'wcsstr',
         'asin_acos', 'exp', '_wcsicmp_unchecked'}
# Kinds whose native reads the build's table: the address r11 holds after the function's lis / addi pair.
TABLES = {'asin_acos': ('CrtAsinAcosNative', 'CrtAsinBuild'), 'exp': ('CrtExpNative', 'CrtExpBuild')}
# The words a function's text must have to be read further: every kind's instructions have one.
KEYS = ('fctidz', 'cntlzd', 'lhzx r11,', '172(r10)', 'li r10,22', 'li r11,22', 'lhz r11,0(r3)', 'b 0x', 'mr ',
        'ori r6,r6,32', 'db16cyc', 'lbz r4,0(r3)', 'fsqrt', 'fctiwz', 'stfd f1,16(r1)')
MASK_RLWINM = re.compile(r'^rlwinm r3,r11,0,(\d+),(\d+)$')
MASK_ANDI = re.compile(r'^andi\. r3,r11,(\d+)$')


# The XDK D3D runtime's GPU wait step (any360/xdk/d3d.h, D3dGpuWaitStep), every form of it: tools/xdk_d3d_wait.py.
_spec = importlib.util.spec_from_file_location('xdk_d3d_wait', Path(__file__).resolve().parent / 'xdk_d3d_wait.py')
xdk_d3d_wait = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(xdk_d3d_wait)


def wait_step(generated):
    """The GPU wait step's address in the generated code, or None (none, or one no form fits: never guessed)."""
    try:
        step, _ = xdk_d3d_wait.recognise(generated)
    except xdk_d3d_wait.Unrecognised as e:
        print('xdk_crt: GPU wait step not bound: ' + str(e), file=sys.stderr)
        return None
    return step['address'] if step else None


class Unrecognised(Exception):
    pass


def functions(generated):
    """(address, [(instruction, helper or None)]) of each function of the generated sources."""
    for path in sorted(Path(generated).glob('*.cpp')):
        if path.name.endswith(('_init.cpp', '_register.cpp')):
            continue
        address, body = None, []
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = DEFINE.match(line)
                if m:
                    if address is not None:
                        yield address, body
                    address, body = int(m.group(1), 16), []
                    continue
                if address is None:
                    continue
                a = ASM.match(line)
                if a:
                    body.append([a.group(1), None])
                    continue
                h = HELPER.search(line)
                if h and body and body[-1][1] is None and body[-1][0].startswith(('bl ', 'b ')):
                    body[-1][1] = h.group(1)
        if address is not None:
            yield address, body


def normalize(address, body):
    out, lis = [], set()
    for i, (ins, helper) in enumerate(body):
        if helper:
            out.append(ins.split()[0] + ' ' + helper)
            continue
        m = LIS.match(ins)
        if m:
            lis.add(m.group(1))
            out.append('lis %s,#' % m.group(1))
            continue
        m = ADDI.match(ins)
        if m and m.group(2) in lis:
            out.append('addi %s,%s,#' % (m.group(1), m.group(2)))
            continue

        def target(t):
            to = int(t.group(1), 16)
            return 'L%+d' % (to - (address + 4 * i)) if 0 <= to - address < 4 * len(body) else 'EXT'
        out.append(re.sub(r'0x([0-9a-f]{8})', target, ins))
    return out


def digest(lines):
    return hashlib.sha256('\n'.join(lines).encode('ascii')).hexdigest()


def ctype_lines(norm):
    """A character class function's lines with its class bits taken out, and the bits; None for another shape."""
    if len(norm) != 7 or not norm[-1] == 'blr':
        return None
    m = MASK_RLWINM.match(norm[-2])
    if m and m.group(1) == m.group(2):
        mask = 1 << (31 - int(m.group(1)))
    else:
        m = MASK_ANDI.match(norm[-2])
        if not m:
            return None
        mask = int(m.group(1))
    return norm[:-2] + ['MASK', 'blr'], mask


def constants(body):
    """The values lis / addi / ori leave in registers, in order, as they are first built (no branches between)."""
    regs, seen = {}, []
    for ins, _ in body:
        m = LIS.match(ins)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            seen.append(regs[m.group(1)])
            continue
        m = ADDI.match(ins)
        if m and m.group(2) in regs:
            regs[m.group(1)] = (regs[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF
            seen.append(regs[m.group(1)])
    return regs, seen


def table_base(body):
    """The address r11 holds at the first load through it (a math function's table)."""
    regs = {}
    for ins, _ in body:
        m = LIS.match(ins)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = ADDI.match(ins)
        if m and m.group(2) in regs:
            regs[m.group(1)] = (regs[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF
            continue
        if re.match(r'^l[a-z]+ f\d+,-?\d+\(r11\)$', ins) and 'r11' in regs:
            return regs['r11']
    raise Unrecognised('no table load through r11')


# pow's constants in the order every known build first loads them from the runtime's pool (lis + lfd).
POW_CONSTANTS = ('zero', 'one', 'huge', 'nan', 'minus_one', 'y_limit', 'integer_limit', 'sixteenth', 'two', 'sixteen')


# The constants of the log pow calls (CrtPowLogBuild), in the order of CrtPowLogBuild's initialiser.
POW_LOG_ROLES = ('sqrt_half', 'ln2_hi', 'p0', 'q0', 'q1', 'p1', 'ln2_lo', 'q2', 'p2', 'two53', 'min', 'half')


def double_loads(body):
    """The distinct addresses a function's lfd read through lis / addi chains, in the order of their first loads."""
    regs, loads = {}, []
    for ins, _ in body:
        m = LIS.match(ins)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = ADDI.match(ins)
        if m:
            if m.group(2) in regs:
                regs[m.group(1)] = (regs[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF
            else:
                regs.pop(m.group(1), None)
            continue
        m = re.match(r'^lfd f\d+,(-?\d+)\((r\d+)\)$', ins)
        if m and m.group(2) in regs:
            at = (regs[m.group(2)] + int(m.group(1))) & 0xFFFFFFFF
            if at not in loads:
                loads.append(at)
            continue
        m = re.match(r'^[a-z]+\.? (r\d+),', ins)
        if m and not ins.startswith(('st', 'cmp')):
            regs.pop(m.group(1), None)
    return loads


def pow_log_build(body, roles):
    """The log's constants of a known build: its signature names the role of each distinct load (null: not one)."""
    loads = double_loads(body)
    if len(loads) != len(roles):
        raise Unrecognised('pow log: %d constants, not %d' % (len(loads), len(roles)))
    build = {r: at for r, at in zip(roles, loads) if r}
    if set(build) != set(POW_LOG_ROLES):
        raise Unrecognised('pow log: roles %s' % sorted(build))
    return build


def pow_build(body):
    """pow's table (its first lis / addi address) and constants (the first ten distinct lis + lfd addresses)."""
    regs, table, loads = {}, None, []
    for ins, _ in body:
        m = LIS.match(ins)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = ADDI.match(ins)
        if m and m.group(2) in regs:
            if table is None:
                table = (regs[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF
            regs.pop(m.group(1), None)
            continue
        m = re.match(r'^lfd f\d+,(-?\d+)\((r\d+)\)$', ins)
        if m and m.group(2) in regs:
            at = (regs[m.group(2)] + int(m.group(1))) & 0xFFFFFFFF
            if at not in loads:
                loads.append(at)
    if table is None or len(loads) != len(POW_CONSTANTS):
        raise Unrecognised('pow: %d pool constants, not %d' % (len(loads), len(POW_CONSTANTS)))
    build = dict(zip(POW_CONSTANTS, loads))
    build['table'] = table
    return build


def locale_pointer(body):
    """The word a strtol core loads the current locale's info from: the load whose result's + 172 it reads."""
    regs = {}
    for i, (ins, _) in enumerate(body):
        m = LIS.match(ins)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = ADDI.match(ins)
        if m and m.group(2) in regs:
            regs[m.group(1)] = (regs[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF
            continue
        m = re.match(r'^lwz (r\d+),(-?\d+)\((r\d+)\)$', ins)
        if m and m.group(3) in regs and i + 1 < len(body) and body[i + 1][0] == 'lwz r11,172(%s)' % m.group(1):
            return (regs[m.group(3)] + int(m.group(2))) & 0xFFFFFFFF
    raise Unrecognised('no locale load in a strtol core')


def save_first(body):
    for _, helper in body[:3]:
        m = re.match(r'^__savegprlr_(\d+)$', helper or '')
        if m:
            return int(m.group(1))
    raise Unrecognised('no __savegprlr_N at a strtol core\'s entry')


def wrapper_moves(body):
    """For an entry made of moves and constants then a tail branch: (target, {register: ('arg', n) | ('const', v)}).
    The entry ends at that branch: the recompiler may have merged the code after it (register save helpers)."""
    end = next((i for i, (ins, _) in enumerate(body[:12]) if ins.startswith('b ')), 0)
    if not end:
        return None
    body = body[:end + 1]
    m = re.match(r'^b 0x([0-9a-f]{8})$', body[-1][0])
    if not m or body[-1][1]:
        return None
    regs = {'r%d' % n: ('arg', n) for n in range(3, 11)}
    for ins, _ in body[:-1]:
        if (mm := re.match(r'^mr (r\d+),(r\d+)$', ins)):
            regs[mm.group(1)] = regs.get(mm.group(2), ('unknown', 0))
        elif (mm := re.match(r'^li (r\d+),(-?\d+)$', ins)):
            regs[mm.group(1)] = ('const', int(mm.group(2)) & 0xFFFFFFFF)
        elif (mm := LIS.match(ins)):
            regs[mm.group(1)] = ('const', (int(mm.group(2)) << 16) & 0xFFFFFFFF)
        elif (mm := ADDI.match(ins)) and regs.get(mm.group(2), ('',))[0] == 'const':
            regs[mm.group(1)] = ('const', (regs[mm.group(2)][1] + int(mm.group(3))) & 0xFFFFFFFF)
        else:
            return None
    return int(m.group(1), 16), regs


def load_signatures():
    return json.loads(SIGNATURES.read_text(encoding='utf-8'))


# The instructions of the runtime's register save and restore helpers, which the recompiler runs a function on into.
HELPER_ASM = re.compile(r'^(?:li r1[12],-?\d+|(?:st|l)vx(?:128)? v\d+,r1[12],r1[12]|(?:st|l)fd f\d+,-?\d+\(r12\)|'
                        r'(?:std|ld) r\d+,-?\d+\(r1\)|(?:stw|lwz) r12,-8\(r1\)|mtlr r12|blr)$')
JUMP = re.compile(r'^b(?!l )[a-z]*[+-]? .*?0x([0-9a-f]{8})$')


def function_end(address, asm):
    """How many of the instructions are the function's own: up to the first blr, tail b or tail bctr that no branch
    before it passes, when what follows is another function's code the recompiler merged with it. After a bctr the code
    can be a switch's cases: from there on, only register save and restore helpers are left out."""
    helpers = len(asm)
    while helpers and HELPER_ASM.match(asm[helpers - 1]):
        helpers -= 1
    furthest, computed = 0, False
    for i, ins in enumerate(asm):
        m = JUMP.match(ins)
        if m:
            to = (int(m.group(1), 16) - address) // 4
            if i < to < len(asm):
                furthest = max(furthest, to)
        computed = computed or ins == 'bctr'
        if i >= furthest and (ins in ('blr', 'bctr') or ins.startswith('b 0x')) and \
                (not computed or i + 1 >= helpers):
            return i + 1
    return len(asm)


def closed_prefix(address, body, norm, length):
    """The first `length` instructions of a body when they are a function of their own that the recompiler merged
    with the code after it: no branch of theirs reaches past them and the last one does not fall through (blr, bctr
    or an unconditional b). Their normalized lines, else None."""
    if not 0 < length < len(body):
        return None
    end = body[length - 1][0]
    if not (end in ('blr', 'bctr') or end.startswith('b ')):
        return None
    cut = normalize(address, body[:length])
    if cut != norm[:length]:
        return None
    last = cut[-1]
    if not (last in ('blr', 'bctr') or last.startswith('b ')):
        return None
    return cut


def recognise(generated, signatures=None):
    signatures = signatures or load_signatures()
    by_hash = {s['sha256']: s for s in signatures['functions']}
    lengths = sorted({s['length'] for s in signatures['functions'] if s.get('length')})
    ctype_hashes = {s['sha256'] for s in signatures['character_class']}
    found = []          # (address, kind, parameters)
    parse = {}          # address -> parse build
    wrappers = {}
    logs, pow_calls = {}, {}  # pow's logs by address; each pow's callees
    for address, body in functions(generated):
        if not body:
            continue
        text = ' '.join(i for i, _ in body)
        if not any(k in text for k in KEYS):
            continue
        norm = normalize(address, body)
        c = ctype_lines(norm)
        if c and digest(c[0]) in ctype_hashes:
            regs, _ = constants(body)
            found.append((address, 'ctype', {'locale': regs['r11'], 'mask': c[1]}))
            continue
        s, merged = by_hash.get(digest(norm)), {}
        if not s:
            for length in lengths:
                cut = closed_prefix(address, body, norm, length)
                s = by_hash.get(digest(cut)) if cut else None
                if s and s.get('length') == length and s['kind'] in GATED:
                    body = body[:length]
                    break
                s = None
        if not s:
            # Any other kind merged with the code after it: found, and marked so that render leaves it out.
            end = function_end(address, [i for i, _ in body])
            own = body[:end]
            if end < len(body):
                cut = normalize(address, own)
                c = ctype_lines(cut)
                if c and digest(c[0]) in ctype_hashes:
                    regs, _ = constants(own)
                    found.append((address, 'ctype', {'locale': regs['r11'], 'mask': c[1], 'merged': True}))
                    continue
                s = by_hash.get(digest(cut))
                if s:
                    body, merged = own, {} if s['kind'] in GATED else {'merged': True}
        if s:
            if s['kind'] in ('strtol', '_strtoi64'):
                build = {'locale_pointer': locale_pointer(body), 'wide64': s['kind'] == '_strtoi64',
                         'registers': s['registers'], 'base': 0, 'flags': 0, 'save_first': save_first(body), **merged}
                parse[address] = build
                found.append((address, s['kind'] + ' core', build))
            elif s['kind'] in TABLES:
                found.append((address, s['kind'], {'table': table_base(body), **merged}))
            elif s['kind'] == 'pow':
                found.append((address, 'pow', {**pow_build(body), **merged}))
                pow_calls[address] = [int(i[3:], 16) for i, _ in body if i.startswith('bl 0x')]
            elif s['kind'] == 'pow_log':
                logs[address] = pow_log_build(body, s['roles']), merged
            else:
                found.append((address, s['kind'], merged))
            continue
        w = wrapper_moves(body)
        if w:
            wrappers[address] = w
    # Entries that end in a bound core, directly or through others: their arguments through the moves.
    changed = True
    while changed:
        changed = False
        for address, (target, regs) in list(wrappers.items()):
            if address in parse or target not in parse:
                continue
            inner = parse[target]
            build = dict(inner)
            ok = True
            arguments = []
            for role, reg in zip(('string', 'end', 'base', 'flags'), inner['registers']):
                if reg is None:
                    arguments.append(None)
                    build[role] = inner[role] if role in ('base', 'flags') else 0
                    continue
                value = regs.get('r%d' % reg, ('unknown', 0))
                if value[0] == 'arg':
                    arguments.append(value[1])
                elif value[0] == 'const' and role in ('end', 'base', 'flags'):
                    arguments.append(None)
                    if role == 'end' and value[1] != 0:
                        ok = False
                    build[role] = value[1]
                else:
                    ok = False
            if not ok or arguments[0] is None or (build['flags'] > 1 and arguments[3] is None):
                continue
            build['registers'] = arguments
            parse[address] = build
            found.append((address, ('_strtoi64' if build['wide64'] else 'strtol') + ' entry', build))
            changed = True
    # pow is bound with the log it calls, a known build; without one, not bound.
    for i, (address, kind, build) in enumerate(found):
        if kind != 'pow':
            continue
        log = [logs[c] for c in pow_calls[address] if c in logs]
        if not log:
            print('xdk_crt: pow 0x%08X not bound: the log it calls is no known build' % address, file=sys.stderr)
            found[i] = None
            continue
        build['log'] = log[0][0]
        build.update(log[0][1])
    found = [f for f in found if f]
    step = wait_step(generated)
    if step is not None:
        found.append((step, 'd3d_wait_step', {}))
    return sorted(found)


def render(found):
    merged = [(a, k) for a, k, p in found if p.get('merged')]
    found = [f for f in found if not f[2].get('merged')]
    lines = ['// Generated by tools/xdk_crt.py from the title\'s generated code: the C runtime functions bound on',
             '// Any360\'s natives (any360/host/xdk_natives.h), found by their instructions. Do not edit.',
             '// floor, ceil, uint64_to_double, memcpy_s, memmove_s, _strtoi64, strlen_words, wcschr, wcsstr, asin_acos,\n'
             '// exp and _wcsicmp_unchecked run as host routines only with --any360_xdk_unchecked=true (their in-game check is\n'
             '// pending).']
    lines += ['// Found, not bound (merged with the code after it, --merged binds it): %s at %08X.' % (k, a) for a, k in merged]
    if not found:
        lines.append('// None in this title.')
        return '\n'.join(lines) + '\n'
    lines += ['#include "any360/host/xdk_natives.h"', '']
    for address, kind, p in found:
        a = '%08X' % address
        if kind == 'ctype':
            lines.append('static const ::any360::xdk::CrtCtypeBuild kCtype_%s{0x%08X, 0x%X};' % (a, p['locale'], p['mask']))
            lines.append('ANY360_XDK_BIND_WITH(%s, CrtCtypeNative, &kCtype_%s)' % (a, a))
        elif kind.startswith(('strtol', '_strtoi64')):
            regs = ['-1' if r is None else str(r) for r in p['registers']]
            lines.append('// %s' % kind)
            lines.append('static const ::any360::host::rexglue::xdk::CrtParseBuild kParse_%s{0x%08X, %s, %s, %s, %s, %s, %uu, %uu, %u};'
                         % (a, p['locale_pointer'], 'true' if p['wide64'] else 'false', regs[0], regs[1], regs[2],
                            regs[3], p['base'], p['flags'], p['save_first']))
            lines.append('ANY360_XDK_BIND_WITH(%s, CrtParseNative, &kParse_%s)' % (a, a))
        elif kind == 'pow':
            lines.append('static const ::any360::xdk::CrtPowBuild kPow_%s{0x%08X, 0x%08X, 0x%08X, 0x%08X, 0, 0x%08X, 0x%08X, '
                         '0x%08X, 0x%08X, 0x%08X, 0x%08X, 0x%08X, {%s}};'
                         % (a, p['table'], p['zero'], p['one'], p['minus_one'], p['sixteenth'], p['two'], p['sixteen'],
                            p['y_limit'], p['huge'], p['nan'], p['integer_limit'],
                            ', '.join('0x%08X' % p['log'][r] for r in POW_LOG_ROLES)))
            lines.append('ANY360_XDK_BIND_WITH(%s, CrtPowNative, &kPow_%s)' % (a, a))
        elif kind in TABLES:
            handler, build = TABLES[kind]
            lines.append('static const ::any360::xdk::%s kTable_%s{0x%08X};  // %s' % (build, a, p['table'], kind))
            lines.append('ANY360_XDK_BIND_WITH(%s, %s, &kTable_%s)' % (a, handler, a))
        else:
            lines.append('ANY360_XDK_BIND(%s, %s)  // %s' % (a, HANDLERS[kind], kind))
    return '\n'.join(lines) + '\n'


def learn(generated, specs):
    wanted = {}
    for spec in specs:
        kind, _, rest = spec.partition('=')
        address, _, options = rest.partition(':')
        wanted[int(address, 16)] = (kind, dict(o.split('=') for o in options.split(',') if o))
    out = []
    for address, body in functions(generated):
        if address not in wanted:
            continue
        kind, options = wanted[address]
        body = body[:function_end(address, [i for i, _ in body])]
        norm = normalize(address, body)
        if kind == 'ctype':
            c = ctype_lines(norm)
            if not c:
                raise Unrecognised('0x%08X is not a character class function' % address)
            out.append(('character_class', {'sha256': digest(c[0]), 'length': len(norm), 'from': '0x%08X' % address}))
            continue
        entry = {'kind': kind, 'sha256': digest(norm), 'length': len(norm), 'from': '0x%08X' % address}
        if 'registers' in options:
            entry['registers'] = [int(r) for r in options['registers'].split('/')]
        out.append(('functions', entry))
    for table, entry in out:
        print(table, json.dumps(entry))
    return 0


# How a title's own sources bind a function: its bind macros (ANY360_XDK_BIND, CRACKDOWN_BIND ...), the runtime's
# hooks, or a definition of the weak symbol itself.
BOUND = (re.compile(r'\b[A-Z][A-Z0-9_]*_BIND(?:_WITH)?\(\s*(?:0x)?([0-9A-Fa-f]{8})\b'),
         re.compile(r'\bREX_HOOK\w*\(\s*(?:sub_)?(?:0x)?([0-9A-Fa-f]{8})\b'),
         re.compile(r'extern\s+"C"\s+void\s+sub_([0-9A-Fa-f]{8})\s*\('))


def bound_in(list_file, source_dir, generated):
    """The addresses the title's sources (a list file of paths) bind themselves; the generated folder is skipped."""
    found = set()
    skip = Path(generated).resolve()
    for line in Path(list_file).read_text(encoding='utf-8').splitlines():
        line = line.strip()
        if not line or not line.endswith(('.cpp', '.cc', '.cxx', '.h', '.hpp', '.inc')):
            continue
        path = Path(line) if Path(line).is_absolute() else Path(source_dir) / line
        try:
            path = path.resolve()
            if skip in path.parents or not path.is_file():
                continue
            text = path.read_text(encoding='utf-8', errors='replace')
        except OSError:
            continue
        for pattern in BOUND:
            found.update(int(a, 16) for a in pattern.findall(text))
    return found


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--generated', required=True)
    p.add_argument('--out')
    p.add_argument('--json')
    p.add_argument('--learn', nargs='+')
    p.add_argument('--except', dest='excluded', default='')
    p.add_argument('--sources')
    p.add_argument('--source-dir', default='.')
    p.add_argument('--module', action='store_true')
    p.add_argument('--merged', action='store_true',
                   help='also bind the functions found merged with the code after them whose native runs at once')
    args = p.parse_args(argv)
    try:
        if args.learn:
            return learn(args.generated, args.learn)
        found = recognise(args.generated)
        excluded = {int(a, 16) for a in args.excluded.replace(';', ',').split(',') if a.strip()}
        if args.sources:
            excluded |= bound_in(args.sources, args.source_dir, args.generated)
        found = [f for f in found if f[0] not in excluded and not (args.module and f[1] == 'd3d_wait_step')]
        if args.merged:
            found = [(a, k, {n: v for n, v in b.items() if n != 'merged'}) for a, k, b in found]
    except Unrecognised as e:
        print('xdk_crt: ' + str(e), file=sys.stderr)
        return 1
    if args.out:
        text = render(found)
        out = Path(args.out)
        if not out.exists() or out.read_text(encoding='utf-8') != text:
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text(text, encoding='utf-8')
    if args.json:
        Path(args.json).write_text(json.dumps([{'address': '0x%08X' % a, 'kind': k, 'build': p} for a, k, p in found],
                                              indent=1) + '\n', encoding='utf-8')
    kinds = {}
    for _, k, _ in found:
        kinds[k] = kinds.get(k, 0) + 1
    print('xdk_crt: ' + (', '.join('%s %d' % kv for kv in sorted(kinds.items())) or 'nothing bound'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
