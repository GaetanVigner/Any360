#!/usr/bin/env python3
"""D3DDevice_CreateTexture in a title's generated code, and its Any360 binding (any360/host/xdk_natives.h).

Finds CreateTexture by its instructions (not by address): a function with the header allocation (`li r3,52`,
`lis r4,25728`: 52 bytes, 0x64800000) whose shape, as normalize() writes it, is one of ROOTS. Each root shape says
where its calls are: the allocator (the header, the base level's memory, the mips'), the header function
(XGSetTextureHeaderEx), the failure paths' frees (a free with a tag, or Crackdown's scoped free: an object at r1 + 144
filled by one function and released by another), its frame and the tags. The header function and what it calls (the
levels count, the size function, a level's bytes, the format's block) must each have one of the shapes in CHAIN, the
shapes checked against Any360's native by host_d3d_texture_tests on every title that has them; the size function's
table of texel bits is read from its `lis`/`addi` pair. Anything else is refused: a binding is never guessed
(Need for Speed: Most Wanted's 2005 CreateTexture, a 40-byte header, is not one of them).

Writes a C++ file:

  static const ::any360::host::rexglue::xdk::D3dTextureBuild kD3dTextureBuild = {...};
  ANY360_XDK_BIND_WITH(<CreateTexture>, D3dCreateTexture, &kD3dTextureBuild)
  ANY360_D3D_TEXTURE_CASE(create_texture, "D3D CreateTexture", __imp__sub_<CreateTexture>, kD3dTextureBuild);

or one with no binding when the folder has no CreateTexture.

  python -I tools/d3d_textures.py --generated <generated folder> --out <file.cpp> [--json <file.json>]
      [--sources <list file> --source-dir <dir>]   the title's own sources (tools/xdk_crt.py, bound_in): a CreateTexture
                                 they bind is left to them, said on a line of the output and in the file
  python -I tools/d3d_textures.py --generated <generated folder> --learn   (prints the shapes found)

CMake: any360_bind_d3d_textures(<target> <generated folder> [MODULE]) (layer/host/rexglue/CMakeLists.txt). A guest DLL
module's file is the same: the native is compiled into the image that binds it (any360/host/module_host.h).
Standard library only, Python 3.8.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xdk_crt  # noqa: E402

DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?sub_([0-9A-F]{8})\)')
# Any function's definition, a guest function's or a register save helper's (__savevmx_98...): it ends the one before.
ANY_DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\(')
ASM = re.compile(r'^\s*// ([a-z].*?)\s*$')
HELPER = re.compile(r'\{\s*0x([0-9A-Fa-f]{8}),\s*(__(?:save|rest)gprlr_\d+)\s*\}')
HEX = re.compile(r'0x([0-9a-f]{8})')
CALL = re.compile(r'^bl 0x([0-9a-f]{8})$')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ADDI = re.compile(r'^addi (r\d+),(r\d+),(-?\d+)$')
# Words of a function's text that make it worth keeping (the root, the size function, the levels count, a level's
# bytes, the format's block).
KEYS = ('lis r4,25728', 'lis r8,48', 'lis r9,48', 'lis r10,48', 'twllei', 'subfic r3,r11,32', 'addi r10,r10,4095', 'addi r11,r11,4095', 'cmplwi cr6,r3,44')
MAX_BODY = 400

# The root shapes (normalize()'s digest): the frame, the index of each call, the scoped free's object, the tags.
#   alloc: the header's, the base level's, the mips'; header: the header function; first / second: the failure
#   paths' frees (each a [put, end] pair for the scoped free).
ROOTS = {
    # Fable II, Call of Duty: Black Ops, Mirror's Edge, Split/Second, Far Cry 3, SvR 2009.
    'b0e514254a1adda8': dict(frame=224, alloc=[14, 43, 54], header=35, first=[48], second=[59], scope=0,
                             tags=[0x24800000, 0xB1800000]),
    # The Simpsons Game, Test Drive Unlimited, GTA IV, Burnout Paradise, Forza Motorsport 2, Sonic the Hedgehog.
    '9353f1637ae2514a': dict(frame=224, alloc=[14, 43, 54], header=35, first=[48], second=[59], scope=0,
                             tags=[0x24800000, 0xB1800000]),
    # Crackdown: the frees through a scoped object at r1 + 144.
    '10f73ba360a23bfc': dict(frame=304, alloc=[14, 43, 57], header=35, first=[49, 51], second=[63, 65], scope=144,
                             tags=[0, 0]),
}
# A level's bytes: how the height is aligned (any360::xdk::D3dLevelRows), in each shape xdk_d3d_level_builds_tests
# proves on the titles that have it.
LEVEL_ROWS = {
    '2938ba98554a4e3c': 'kByKind',    # The Simpsons Game, GTA IV, Burnout Paradise.
    '45cdc64e6d4e3614': 'kByKind',    # Crackdown, Forza Motorsport 2, Sonic the Hedgehog.
    'a949aa41fc60f8bd': 'kByKind',    # Fable II, Mirror's Edge, SvR 2009.
    'f3297863784b3db7': 'kByKind',    # Call of Duty: Black Ops, Split/Second, Far Cry 3.
    'e02965f8d496ccd1': 'kAlways32',  # Test Drive Unlimited, Need for Speed: Most Wanted.
}
# The header function and its callees, in the order of their first call (levels, size, level bytes, format block):
# every shape host_d3d_texture_tests checked against the native.
CHAIN = {
    'header': {'2d9fe2b9b5742fff', '68e090fb6af9c113', 'a259a699caf3bd21', 'a8b158abdd588bca', 'dd581ffca7d74f9d', 'e135f1c8b44634d9'},
    'levels': {'6bc5dadee218e4a0', 'e5177aef65da610d'},
    'size': {'0ae44e3c68244e98', '349d3544c7bbefc2', '640dd1c651f8c259', '70c5d640ad2f2201', 'caeedb6366dd8f78'},
    'level': set(LEVEL_ROWS),
    'block': {'623583c784755d9e'},
}


# The header functions of the runtimes that lay a line texture (type 20) out as a 2D one (its mips packed, its rows
# aligned on 32: Test Drive Unlimited's): the native declines line textures there.
LINE_AS_2D = {'68e090fb6af9c113'}


class Unrecognised(Exception):
    pass


def functions(generated):
    """{address: [instruction text]} of the functions of the generated sources that mention a key word."""
    out = {}
    for path in sorted(Path(generated).glob('*.cpp')):
        if path.name.endswith(('_init.cpp', '_register.cpp')):
            continue
        address, body = None, []
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                if ANY_DEFINE.match(line):
                    if address is not None and len(body) <= MAX_BODY and any(k in s for s in body for k in KEYS):
                        out[address] = body
                    m = DEFINE.match(line)
                    address, body = int(m.group(1), 16) if m else None, []
                    continue
                if address is None:
                    continue
                a = ASM.match(line)
                if a:
                    body.append(a.group(1))
        if address is not None and len(body) <= MAX_BODY and any(k in s for s in body for k in KEYS):
            out[address] = body
    return out


def helpers(generated):
    names = {}
    for path in Path(generated).glob('*_init.cpp'):
        for m in HELPER.finditer(path.read_text(encoding='utf-8', errors='replace')):
            names[int(m.group(1), 16)] = m.group(2)
    return names


def normalize(address, body, saves):
    """The instructions with branch targets inside the function as @<index>, calls of the register save helpers by
    name and other calls as X, and an address made by `lis rN,A` then `addi rN,rN,B` as A, B (the table's place)."""
    end = address + 4 * len(body)
    out, made = [], set()
    for i in body:
        m = CALL.match(i)
        if m:
            t = int(m.group(1), 16)
            out.append('bl ' + saves.get(t, 'X'))
            continue
        m = re.match(r'^b 0x([0-9a-f]{8})$', i)
        if m and int(m.group(1), 16) in saves:
            out.append('b ' + saves[int(m.group(1), 16)])
            continue
        m = LIS.match(i)
        if m and any(re.match(r'^addi %s,%s,-?\d+$' % (m.group(1), m.group(1)), j) for j in body):
            made.add(m.group(1))
            out.append('lis %s,A' % m.group(1))
            continue
        m = ADDI.match(i)
        if m and m.group(1) == m.group(2) and m.group(1) in made:
            out.append('addi %s,%s,B' % (m.group(1), m.group(1)))
            continue
        out.append(HEX.sub(lambda t: '@%d' % ((int(t.group(1), 16) - address) // 4)
                           if address <= int(t.group(1), 16) < end else 'X', i))
    return out


def digest(address, body, saves):
    return hashlib.sha256('\n'.join(normalize(address, body, saves)).encode('ascii')).hexdigest()[:16]


def call_target(body, index):
    m = CALL.match(body[index]) if 0 <= index < len(body) else None
    if not m:
        raise Unrecognised('no call at instruction %d' % index)
    return int(m.group(1), 16)


def table_of(body):
    regs = {}
    for i in body:
        m = LIS.match(i)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = ADDI.match(i)
        if m and m.group(1) == m.group(2) and m.group(1) in regs:
            return (regs[m.group(1)] + int(m.group(3))) & 0xFFFFFFFF
    raise Unrecognised('the size function makes no table address')


def chain(funcs, header, saves):
    """The header function's callees in the order of their first call, by role, each checked against CHAIN."""
    order, seen = [], set()

    def walk(a):
        if a in seen:
            return
        seen.add(a)
        order.append(a)
        if a not in funcs:
            raise Unrecognised('sub_%08X: not a function the header chain has' % a)
        for i in funcs[a]:
            m = CALL.match(i)
            if m and int(m.group(1), 16) not in saves:
                walk(int(m.group(1), 16))
    walk(header)
    if len(order) != 5:
        raise Unrecognised('the header function reaches %d functions, not 5' % len(order))
    roles = dict(zip(['header', 'levels', 'size', 'level', 'block'], order))
    shapes = {role: digest(a, funcs[a], saves) for role, a in roles.items()}
    return roles, shapes


def recognise(generated, learn=False):
    """(build dict or None, [notes]). Raises Unrecognised on a CreateTexture it cannot take."""
    funcs = functions(generated)
    saves = helpers(generated)
    candidates = [a for a, body in funcs.items() if 'lis r4,25728' in body and 'li r3,52' in body]
    notes, builds = [], []
    for a in sorted(candidates):
        body = funcs[a]
        shape = digest(a, body, saves)
        form = ROOTS.get(shape)
        if learn:
            print('root sub_%08X %s (%d instructions)%s' % (a, shape, len(body), '' if form else ' NOT A ROOT SHAPE'))
        if not form and learn:
            form = next((f for f in ROOTS.values() if (len(body) == 77) == (f['frame'] == 304)), None)
        if not form:
            notes.append('sub_%08X: a header allocation of 52 bytes in a shape not read (%s)' % (a, shape))
            continue
        alloc = [call_target(body, i) for i in form['alloc']]
        if len(set(alloc)) != 1:
            raise Unrecognised('sub_%08X: its three allocations call different functions' % a)
        header = call_target(body, form['header'])
        roles, shapes = chain(funcs, header, saves)
        if learn:
            for role in ('header', 'levels', 'size', 'level', 'block'):
                print('  %-6s sub_%08X %s%s' % (role, roles[role], shapes[role],
                                                '' if shapes[role] in CHAIN[role] else ' NOT CHECKED'))
        bad = [r for r in shapes if shapes[r] not in CHAIN[r]]
        if bad and not learn:
            raise Unrecognised('sub_%08X: %s in a shape not checked against the native' % (
                a, ', '.join('%s sub_%08X %s' % (r, roles[r], shapes[r]) for r in bad)))
        if LEVEL_ROWS.get(shapes['level']) == 'kAlways32' and shapes['header'] not in LINE_AS_2D and not learn:
            raise Unrecognised('sub_%08X: a level aligned to 32 rows in every dimension, line textures not declined' % a)
        first = [call_target(body, i) for i in form['first']]
        second = [call_target(body, i) for i in form['second']]
        if first != second:
            raise Unrecognised('sub_%08X: its two failure paths free through different functions' % a)
        scoped = form['scope'] != 0
        builds.append(dict(
            function=a, alloc=alloc[0], free=first[-1] if scoped else first[0], scope_put=first[0] if scoped else 0,
            scope_end=first[1] if scoped else 0, header=header, frame=form['frame'],
            table=table_of(funcs[roles['size']]), scope_object=form['scope'],
            header_alloc=a + 4 * (form['alloc'][0] + 1), base_alloc=a + 4 * (form['alloc'][1] + 1),
            mip_alloc=a + 4 * (form['alloc'][2] + 1), header_call=a + 4 * (form['header'] + 1),
            first_free=[a + 4 * (i + 1) for i in form['first']] + ([0] if not scoped else []),
            second_free=[a + 4 * (i + 1) for i in form['second']] + ([0] if not scoped else []),
            header_free_tag=form['tags'][0], memory_free_tag=form['tags'][1],
            line_as_2d=int(shapes['header'] in LINE_AS_2D)))
    if len(builds) > 1:
        raise Unrecognised('two CreateTexture candidates: %s' % ', '.join('sub_%08X' % b['function'] for b in builds))
    return (builds[0] if builds else None), notes


def bindings(build, left=False):
    lines = ['// Generated by tools/d3d_textures.py from the title\'s generated code: D3DDevice_CreateTexture bound on',
             '// Any360\'s native (any360/host/xdk_natives.h, D3dCreateTexture). Do not edit.',
             '#include "any360/host/d3d_cases.h"', '#include "any360/host/xdk_natives.h"', '']
    if not build:
        return '\n'.join(lines + ['// No CreateTexture of a shape read in this folder.', ''])
    if left:
        return '\n'.join(lines + ['// CreateTexture 0x%08X: left to the title, whose own sources bind it.'
                                  % build['function'], ''])
    sym = lambda a: '&sub_%08X' % a if a else 'nullptr'  # noqa: E731
    externs = sorted({build[k] for k in ('alloc', 'free', 'scope_put', 'scope_end', 'header') if build[k]})
    lines += ['extern "C" void sub_%08X(PPCContext& __restrict ctx, uint8_t* base);' % a for a in externs]
    lines += ['', 'static const ::any360::host::rexglue::xdk::D3dTextureBuild kD3dTextureBuild = {',
              '    %s, %s, %s, %s, %s,' % (sym(build['alloc']), sym(0 if build['scope_put'] else build['free']),
                                         sym(build['scope_put']), sym(build['scope_end']), sym(build['header'])),
              '    0x%08Xu, %du, 0x%08Xu, %du,' % (build['function'], build['frame'], build['table'],
                                                 build['scope_object']),
              '    0x%08Xu, 0x%08Xu, 0x%08Xu, 0x%08Xu,' % (build['header_alloc'], build['base_alloc'],
                                                         build['mip_alloc'], build['header_call']),
              '    {0x%08Xu, 0x%08Xu}, {0x%08Xu, 0x%08Xu},' % tuple(build['first_free'] + build['second_free']),
              '    0x%08Xu, 0x%08Xu, %du};' % (build['header_free_tag'], build['memory_free_tag'],
                                         build.get('line_as_2d', 0)),
              'ANY360_XDK_BIND_WITH(%08X, D3dCreateTexture, &kD3dTextureBuild)' % build['function'],
              'ANY360_D3D_TEXTURE_CASE(create_texture, "D3D CreateTexture", __imp__sub_%08X, kD3dTextureBuild);'
              % build['function'], '']
    return '\n'.join(lines)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--generated', required=True)
    p.add_argument('--out')
    p.add_argument('--json')
    p.add_argument('--learn', action='store_true')
    xdk_crt.source_options(p)
    args = p.parse_args(argv)
    try:
        build, notes = recognise(args.generated, args.learn)
    except Unrecognised as e:
        print('d3d_textures: %s: %s' % (args.generated, e), file=sys.stderr)
        return 1
    for n in notes:
        print('d3d_textures: %s' % n)
    if args.learn:
        print(json.dumps(build, indent=1) if build else 'no CreateTexture')
        return 0
    if args.out:
        found = [('CreateTexture', build['function'])] if build else []
        text = bindings(build, bool(xdk_crt.left_to_title('d3d_textures', found, args)))
        out = Path(args.out)
        if not out.exists() or out.read_text(encoding='utf-8') != text:
            out.write_text(text, encoding='utf-8')
    if args.json:
        Path(args.json).write_text(json.dumps(build or {}, indent=1) + '\n', encoding='utf-8')
    return 0


if __name__ == '__main__':
    sys.exit(main())
