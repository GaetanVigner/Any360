#!/usr/bin/env python3
"""The C runtime functions of a title's generated code that Any360 has natives for, and their bindings
(any360/host/xdk_natives.h): found by their instructions, never by address.

Each known build of a function is a signature in tools/xdk_crt_signatures.json: the SHA-256 of its instructions
normalized (branch targets inside the function as offsets, others as EXT, the values lis / addi build as #, the ABI's
register save and restore helpers by name), with what its native needs to know about that build (where the strtol
core finds its arguments). A function of the generated code whose first instructions are a known build closed on
themselves (none of their branches leaves them, the last does not fall through: the recompiler merged the build with
the code after it) is that build. From the matched body the tool reads the rest: the static locale and the class bits of a
character class function (isdigit, isalpha, isspace...), the word holding the current locale of a strtol core, the
first register its __savegprlr_N keeps. Entries that only move arguments and constants before a tail branch to a
bound strtol core or to another such entry (strtol, atoi, _atoi64, _strtoi64...) are bound too, with their arguments
worked out through the moves.

Writes a C++ file of bindings:

  static const ::any360::xdk::CrtCtypeBuild kCtype_82ABF4B8{0x82BA43E8, 0x4};
  ANY360_XDK_BIND_WITH(82ABF4B8, CrtCtypeNative, &kCtype_82ABF4B8)
  ANY360_XDK_BIND(82AB5EC8, CrtFloorNative)

A native not yet checked in game (--any360_xdk_verify=true; docs/coverage/verified_handlers.json) runs only with
--any360_xdk_unchecked=true.

  python -I tools/xdk_crt.py --generated <title's generated folder> --out <file.cpp> [--json <file.json>]
      [--except <address>,...]   functions the title still binds to a copy of its own, left out until it drops it
      [--sources <list file> --source-dir <dir>]   the title's own sources (one path a line, relative to the dir):
                                 a function they already bind (ANY360_XDK_BIND, <TITLE>_BIND, REX_HOOK..., REX_FUNC, an
                                 extern "C" sub_<address>) is left out, so the two never define the same symbol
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
DATABASE = Path(__file__).resolve().parent.parent / 'db' / 'xdk.json'
# The macros that define a guest function, in generated code (DEFINE) and in a title's own sources (DEFINED).
DEFINITION_MACROS = ('DEFINE_REX_FUNC', 'PPC_FUNC_IMPL', 'REX_FUNC')
DEFINE = re.compile(r'^(?:%s)\((?:__imp__)?sub_([0-9A-F]{8})\)' % '|'.join(DEFINITION_MACROS))
# Any function's definition, a guest function's or a register save helper's (__savevmx_98...): it ends the one before.
ANY_DEFINE = re.compile(r'^(?:%s)\(' % '|'.join(DEFINITION_MACROS))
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
            'qsort': 'CrtQsortNative', 'QueryPerformanceCounter': 'XapiQueryPerformanceCounter',
            'QueryPerformanceCounter (once)': 'XapiQueryPerformanceCounterOnce',
            'd3d_wait_step': 'D3dGpuWaitStep'}
# The only kinds a merged build (closed_prefix) is bound as.
MERGED_KINDS = {'floor', 'ceil', 'uint64_to_double', 'memcpy_s', 'memmove_s', 'strlen_words', 'wcschr', 'wcsstr',
         'asin_acos', 'exp', '_wcsicmp_unchecked'}
# Kinds whose native reads the build's table: the address r11 holds after the function's lis / addi pair.
TABLES = {'asin_acos': ('CrtAsinAcosNative', 'CrtAsinBuild'), 'exp': ('CrtExpNative', 'CrtExpBuild')}
# The words a function's text must have to be read further: every kind's instructions have one.
KEYS = ('fctidz', 'cntlzd', 'lhzx r11,', '172(r10)', 'li r10,22', 'li r11,22', 'lhz r11,0(r3)', 'b 0x', 'mr ',
        'ori r6,r6,32', 'db16cyc', 'lbz r4,0(r3)', 'fsqrt', 'fctiwz', 'stfd f1,16(r1)', 'mftb ', 'twllei r')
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


def functions(generated, having=None):
    """(address, [(instruction, helper or None)]) of each function of the generated sources; `having`: only of the
    files that hold this text (bytes)."""
    for path in sorted(Path(generated).glob('*.cpp')):
        if path.name.endswith(('_init.cpp', '_register.cpp')):
            continue
        if having is not None and having not in path.read_bytes():
            continue
        address, body = None, []
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                if ANY_DEFINE.match(line):
                    if address is not None:
                        yield address, body
                    m = DEFINE.match(line)
                    address, body = int(m.group(1), 16) if m else None, []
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


def recognise(generated, signatures=None, seen=None):
    """The functions found; `seen`, when given, receives the address of every function of the generated code."""
    signatures = signatures or load_signatures()
    by_hash = {s['sha256']: s for s in signatures['functions']}
    lengths = sorted({s['length'] for s in signatures['functions'] if s.get('length')})
    ctype_hashes = {s['sha256'] for s in signatures['character_class']}
    found = []          # (address, kind, parameters)
    parse = {}          # address -> parse build
    wrappers = {}
    logs, pow_calls = {}, {}  # pow's logs by address; each pow's callees
    for address, body in functions(generated):
        if seen is not None:
            seen.add(address)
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
        s = by_hash.get(digest(norm))
        merged = False
        if not s:
            for length in lengths:
                cut = closed_prefix(address, body, norm, length)
                s = by_hash.get(digest(cut)) if cut else None
                if s and s.get('length') == length and s['kind'] in MERGED_KINDS:
                    body = body[:length]
                    merged = True
                    break
                s = None
        if s:
            if s['kind'] in ('strtol', '_strtoi64'):
                build = {'locale_pointer': locale_pointer(body), 'wide64': s['kind'] == '_strtoi64',
                         'registers': s['registers'], 'base': 0, 'flags': 0, 'save_first': save_first(body)}
                parse[address] = build
                found.append((address, s['kind'] + ' core', build))
            elif s['kind'] in TABLES:
                table = {'table': table_base(body)}
                if merged and s.get('merged_handler'):
                    table['handler'] = s['merged_handler']
                found.append((address, s['kind'], table))
            elif s['kind'] == 'pow':
                found.append((address, 'pow', pow_build(body)))
                pow_calls[address] = [int(i[3:], 16) for i, _ in body if i.startswith('bl 0x')]
            elif s['kind'] == 'pow_log':
                logs[address] = pow_log_build(body, s['roles'])
            else:
                found.append((address, s['kind'], {}))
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
        build['log'] = log[0]
    found = [f for f in found if f]
    step = wait_step(generated)
    if step is not None:
        found.append((step, 'd3d_wait_step', {}))
    return sorted(found)


def known_missing(found, seen, database=None):
    """[(address, name)] of the functions db/xdk.json has in this title for this tool to bind, in the generated code
    and not found there. The title is the one with the most of the found addresses."""
    if database is None:
        database = json.loads(DATABASE.read_text(encoding='utf-8'))
    titles = {}
    for entry in database:
        if entry.get('any360') != 'native' or not (entry['name'] in HANDLERS or 'xdk_crt.py' in entry.get('note', '')):
            continue
        for title, addresses in entry['titles'].items():
            for address in [addresses] if isinstance(addresses, str) else addresses:
                titles.setdefault(title, {})[int(address, 16)] = entry['name']
    bound = {f[0] for f in found}
    title = max(titles, key=lambda t: len(bound & set(titles[t])), default=None)
    if title is None or not bound & set(titles[title]):
        return []
    return sorted((a, n) for a, n in titles[title].items() if a in seen and a not in bound)


def bound_addresses(text):
    return {int(a, 16) for a in re.findall(r'^ANY360_XDK_BIND(?:_WITH)?\(([0-9A-F]{8}),', text, re.M)}


def render(found):
    lines = ['// Generated by tools/xdk_crt.py from the title\'s generated code: the C runtime functions bound on',
             '// Any360\'s natives (any360/host/xdk_natives.h), found by their instructions. Do not edit.',
             '// _strtoi64, _wcsicmp_unchecked and the merged asin_acos run as host routines only with\n'
             '// --any360_xdk_unchecked=true (their in-game check is pending), QueryPerformanceCounter too.']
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
            handler = p.get('handler', handler)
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


# How a title's own sources bind a function: its bind macros (ANY360_XDK_BIND, SONIC06_BIND_D3D ...), the runtime's
# hooks, a definition of the weak symbol itself, or one by the generated code's own macros (DEFINED).
BOUND = (re.compile(r'\b[A-Z][A-Z0-9_]*_BIND(?:_[A-Z0-9_]+)?\(\s*(?:0x)?([0-9A-Fa-f]{8})\b'),
         re.compile(r'\bREX_HOOK\w*\(\s*(?:sub_)?(?:0x)?([0-9A-Fa-f]{8})\b'),
         re.compile(r'extern\s+"C"\s+void\s+sub_([0-9A-Fa-f]{8})\s*\('))
# A definition by one of those macros: its body follows, which a declaration (REX_FUNC(sub_X);) does not have. Read with
# the comments out (COMMENT also matches the literals, kept: a // in a string starts no comment).
DEFINED = re.compile(r'\b(?:%s)\s*\(\s*(?:__imp__)?sub_([0-9A-Fa-f]{8})\s*\)\s*\{' % '|'.join(DEFINITION_MACROS))
COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])\'', re.S)


def without_comments(text):
    return COMMENT.sub(lambda m: ' ' if m.group(0).startswith('/') else m.group(0), text)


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
        found.update(int(a, 16) for a in DEFINED.findall(without_comments(text)))
    return found


def source_options(parser):
    """The options every binding tool names the title's own sources with (layer/host/rexglue/CMakeLists.txt)."""
    parser.add_argument('--sources')
    parser.add_argument('--source-dir', default='.')


def left_to_title(tool, functions, args):
    """The addresses among `functions` ((name, address) of what `tool` would bind) that the title's own sources bind, one
    line printed for each: a native a title does without always shows in the build's log."""
    own = bound_in(args.sources, args.source_dir, args.generated) if args.sources else set()
    left = [(name, address) for name, address in functions if address in own]
    for name, address in left:
        print('%s: %s 0x%08X left to the title: its own sources bind it' % (tool, name, address))
    return {address for _, address in left}


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--generated', required=True)
    p.add_argument('--out')
    p.add_argument('--json')
    p.add_argument('--learn', nargs='+')
    p.add_argument('--except', dest='excluded', default='')
    source_options(p)
    p.add_argument('--module', action='store_true')
    args = p.parse_args(argv)
    try:
        if args.learn:
            return learn(args.generated, args.learn)
        seen = set()
        found = recognise(args.generated, seen=seen)
        excluded = {int(a, 16) for a in args.excluded.replace(';', ',').split(',') if a.strip()}
        missing = [(a, n) for a, n in known_missing(found, seen) if a not in excluded]
        ours = [(k, a) for a, k, _ in found if a not in excluded and not (args.module and k == 'd3d_wait_step')]
        excluded |= left_to_title('xdk_crt', ours + [(n, a) for a, n in missing], args)
        found = [f for f in found if f[0] not in excluded and not (args.module and f[1] == 'd3d_wait_step')]
    except Unrecognised as e:
        print('xdk_crt: ' + str(e), file=sys.stderr)
        return 1
    missing = [(a, n) for a, n in missing if a not in excluded]
    if missing:
        print('xdk_crt: NOT BOUND, in db/xdk.json for this title but no known build here: '
              + ', '.join('%s 0x%08X' % (n, a) for a, n in missing), file=sys.stderr)
    if args.out:
        text = render(found)
        out = Path(args.out)
        if out.exists():
            lost = bound_addresses(out.read_text(encoding='utf-8')) - {f[0] for f in found} - excluded
            if lost:
                print('xdk_crt: LOST, bound by the last run and not by this one: '
                      + ', '.join('0x%08X' % a for a in sorted(lost)), file=sys.stderr)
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
