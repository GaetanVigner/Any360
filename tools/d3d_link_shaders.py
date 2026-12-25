#!/usr/bin/env python3
"""D3D_LinkShaders in a title's generated code, and the line that binds it to Any360's native
(any360/host/d3d_draw.h, LinkShadersWith).

The runtime's function gives a vertex shader's export instructions the registers the pixel shader reads. Its builds
differ in four places, read here from the title's own instructions: the register its first argument comes in (r3, or r4
after the device), the byte whose low 3 bits at 7 say nothing to link (or no such test), the word
of the counts, the first word of the outputs. Everything else, in it and in the two functions it calls, must be one of
the shapes host_d3d_link_shaders_tests runs against the native; anything else is refused.

  python -I tools/d3d_link_shaders.py --generated <generated folder> [--learn]

Standard library only, Python 3.8.
"""
import argparse
import hashlib
import re
import sys
from pathlib import Path

DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?sub_([0-9A-F]{8})\)')
ASM = re.compile(r'^\s*// ([a-z].*?)\s*$')
CALL = re.compile(r'^bl 0x([0-9a-f]{8})$')
TARGET = re.compile(r'0x([0-9a-f]{8})')
# The last register the program word gets in its bits 20-23: LinkShaders alone does it so.
MARK = re.compile(r'^rlwimi r\d+,r\d+,20,8,11$')
MARK_BYTES = re.compile(rb'rlwimi r\d+,r\d+,20,8,11')
MAX_BODY = 90

# Shape (digest() with the parameters blanked) -> (first argument's register, whether the byte is tested).
ROOTS = {'5ee5a7df96b66fd3': (3, False), '362424c03e9b483d': (3, True), 'be3491d1c3678d08': (3, True),
         '6ed7e604528dfdae': (4, True)}
EMPTY = {'febeff2760e586fa', 'fa3453007c211ecd', '9ec148355704b2eb', 'a15270d8e0e32477'}   # the function that empties an output's export instructions
REMAP = {'36660f822e40f5d7', 'aa796d2bc641d7e3', '88c81bb6c8433a5f', 'df84dc7ee108cf6b'}   # the one that gives them the input's register


class Unrecognised(Exception):
    pass


def functions(generated):
    """{address: instructions} of the functions short enough to be one of the three, from the files that hold the last
    register's instruction and those of the functions these call."""
    files = sorted(Path(generated).glob('**/*recomp*.cpp'))
    marked = {p for p in files if MARK_BYTES.search(p.read_bytes())}
    out = parsed(p for p in files if p in marked)
    called = {'sub_%s)' % m.group(1).upper() for body in out.values() if any(MARK.match(i) for i in body)
              for m in map(CALL.match, body) if m}
    if not called:
        return out
    defines = re.compile('|'.join(sorted(map(re.escape, called))).encode('ascii'))
    return parsed(p for p in files if p in marked or defines.search(p.read_bytes()))


def parsed(paths):
    out = {}
    for path in paths:
        address, body = None, []
        for line in path.read_text(encoding='utf-8', errors='replace').split('\n'):
            if line and line[0] not in ' \t\r}':
                m = DEFINE.match(line)
                if m:
                    if address is not None and len(body) <= MAX_BODY:
                        out[address] = body
                    address, body = int(m.group(1), 16), []
                continue
            if address is not None and len(body) <= MAX_BODY:
                m = ASM.match(line)
                if m:
                    body.append(m.group(1))
        if address is not None and len(body) <= MAX_BODY:
            out[address] = body
    return out


def blanked(address, body, holes):
    """The instructions with branch targets inside the function as @<index>, the others as X, and each hole's number
    (an instruction's index) as its name."""
    end = address + 4 * len(body)
    out = []
    for i, ins in enumerate(body):
        ins = TARGET.sub(lambda t: '@%d' % ((int(t.group(1), 16) - address) // 4)
                         if address <= int(t.group(1), 16) < end else 'X', ins)
        if i in holes:
            ins = re.sub(r'\b\d+(?=\(r\d+\)$)|(?<=,)\d+$', holes[i], ins, count=1)
        out.append(ins)
    return out


def digest(address, body, holes):
    return hashlib.sha256('\n'.join(blanked(address, body, holes)).encode('ascii')).hexdigest()[:16]


def number(ins):
    m = re.search(r'(\d+)\(r\d+\)$|,(\d+)$', ins)
    return int(m.group(1) or m.group(2))


def parameters(body):
    """({name: value}, {instruction index: name}) of the function or of one it calls: each load of the counts' word,
    the byte's, the sum's constant."""
    found, holes = {}, {}

    def hole(i, name):
        value = number(body[i])
        if found.setdefault(name, value) != value:
            raise Unrecognised('two values of %s: %d and %d' % (name, found[name], value))
        holes[i] = name

    for i, ins in enumerate(body):
        later = body[i + 1:i + 7]
        m = re.match(r'lbz (r\d+),\d+\(r\d+\)$', ins)
        if m and re.match(r'clrlwi r\d+,%s,29$' % m.group(1), next((x for x in later if m.group(1) in x), '')):
            hole(i, 'no_link_byte')
        m = re.match(r'lwz (r\d+),\d+\(r\d+\)$', ins)
        if m and re.match(r'(rlwinm\. r\d+,%s,0,1[34],1[34]|rlwinm r\d+,%s,27,27,31|clrlwi\. r\d+,%s,27)$' % ((m.group(1),) * 3),
                          next((x for x in later if m.group(1) in x), '')):
            hole(i, 'counts')
        m = re.match(r'addi (r\d+),\1,(\d+)$', ins)
        if m and any(re.match(r'rlwinm r\d+,%s,2,0,29$' % m.group(1), x) for x in later):
            hole(i, 'outputs')
    return found, holes


def recognise(generated, learn=False):
    """The function's address and parameters, or None when the folder has no such function."""
    return recognise_in(functions(generated), learn)


def recognise_in(funcs, learn=False):
    builds = []
    for address, body in sorted(funcs.items()):
        if not any(MARK.match(i) for i in body) or not any(re.match(r'addi r\d+,r\d+,32$', i) for i in body):
            continue
        calls = []
        for i in body[2:]:
            m = CALL.match(i)
            if m and int(m.group(1), 16) not in calls:
                calls.append(int(m.group(1), 16))
        if len(calls) != 2 or any(c not in funcs for c in calls):
            continue
        values, holes = parameters(body)
        shapes = [digest(address, body, holes)]
        for c in calls:
            own, own_holes = parameters(funcs[c])
            shapes.append(digest(c, funcs[c], own_holes))
            for name, value in own.items():
                if values.get(name) != value:
                    raise Unrecognised('sub_%08X: %s is %s, %d in sub_%08X' % (address, name, values.get(name), value, c))
        if learn:
            print('sub_%08X root %s empty %s remap %s %s' % (address, *shapes, values))
            continue
        if shapes[0] not in ROOTS or shapes[1] not in EMPTY or shapes[2] not in REMAP:
            raise Unrecognised('sub_%08X: a shape not run against the native (%s)' % (address, ' '.join(shapes)))
        first, tested = ROOTS[shapes[0]]
        if tested != ('no_link_byte' in values) or not {'counts', 'outputs'} <= values.keys():
            raise Unrecognised('sub_%08X: its parameters are not all read (%s)' % (address, values))
        builds.append(dict(function=address, first=first, no_link_byte=values.get('no_link_byte'),
                           counts=values['counts'], outputs=values['outputs']))
    if len(builds) > 1:
        raise Unrecognised('two candidates: ' + ', '.join('sub_%08X' % b['function'] for b in builds))
    return builds[0] if builds else None


def byte(build):
    """The byte's offset, or the value that says the function does not test it."""
    if build['no_link_byte'] is None:
        return '::any360::host::rexglue::d3d_draw::kNoLinkByteUnread'
    return str(build['no_link_byte'])


def handler(build):
    return 'LinkShadersWith<%d, %s, %d, %d>' % (build['first'], byte(build), build['counts'], build['outputs'])


def case(build):
    """The self-test's line for the same form (any360/host/d3d_cases.h)."""
    return ('ANY360_D3D_CASE(link_shaders, "D3D_LinkShaders", __imp__sub_%08X, state::ShaderLinkWith<%d, %s, %d, %d>);'
            % (build['function'], build['first'], byte(build), build['counts'], build['outputs']))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--generated', required=True)
    ap.add_argument('--learn', action='store_true', help='print the shapes found')
    args = ap.parse_args()
    try:
        build = recognise(args.generated, args.learn)
    except Unrecognised as e:
        sys.exit('d3d_link_shaders: %s' % e)
    if not args.learn:
        print('ANY360_D3D_BIND(%08X, %s)\n%s' % (build['function'], handler(build), case(build)) if build
              else 'no LinkShaders here')
    return 0


if __name__ == '__main__':
    sys.exit(main())
