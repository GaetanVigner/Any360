#!/usr/bin/env python3
"""The shader flush of a title's D3D runtime (what its draws call for the dirty bits 17-20) in its generated code, the
line that binds it to Any360's native (any360/host/d3d_draw.h, FlushShadersOrOriginal or FlushShadersWith) and what d3d_draw::g_runtime needs.

    python -I tools/d3d_flush_shaders.py <title> [<title> ...]
    python -I tools/d3d_flush_shaders.py --learn <title> [...]     the digest of each function of the build

The flush and the functions it calls (its shader control, the constant lists, the patched copies, the copy into the
command buffer, the copies' patch; the link by tools/d3d_link_shaders.py) must each be one of SHAPES: every instruction,
the device's offsets by their names in the title's d3d_layout.json, those with no name there by the order they come in.
SHAPES says what these are: two are fields of the layout (FIELDS, read here for tools/d3d_layout_map.py), the others the
native's parameters. Anything else is refused with the reason. SHAPES holds the shapes host_d3d_flush_shaders_tests runs
against the native, nothing else. Standard library only, Python 3.8.
"""
import hashlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_draw_helpers  # noqa: E402
import d3d_link_shaders  # noqa: E402

FIELDS = ('shader_interpolation', 'color_control')
# {function of the build: {digest: the unnamed offsets it holds, in order}}
SHAPES = {
    'flush': {'65308f56fcbe4cf7': ('color_control', 'shader_interpolation'),           # Crackdown, Forza Motorsport 2
              '9e674e5a72f584e0': ('hold', 'color_control', 'shader_interpolation'),   # The Simpsons Game
              '386290fdca79b39c': ('hold', 'color_control', 'shader_interpolation'),   # GTA IV
              'eeaa5a2b8eeae89d': ('hold', 'color_control', 'shader_interpolation')},  # Burnout Paradise
    'control': {'427992cb2fe65aed': (),                       # Crackdown, Forza Motorsport 2
                '839e17fd7e9cad05': ('hold',),                # The Simpsons Game
                '4842b53761b35903': ('hold', 'hold_state')},  # GTA IV, Burnout Paradise
    'list': {'5ce24294b1cfb272': (), 'd99f3ec93cd1b59b': ()},
    'cache': {'b55ceb8579ceea82': (), '86a2b91ef29099e5': (), 'e8a683b7481c7285': ()},
    'copy': {'92a9ae9f9ee1f555': (), '25c0b5715339479c': (), '991f7cbd0bef1d03': (), '58a14b4916cf14bd': ()},
    'patch': {'45f8310925f9ce58': (), '9aecc66e63f4b119': ()},
}
# The bits each flush's own instructions hold, which the native takes from the layout.
MASKS = {'65308f56fcbe4cf7': {'shader_flag_mask': 0x01, 'depth_word_mask': 0x40},
         '9e674e5a72f584e0': {'shader_flag_mask': 0x80, 'depth_word_mask': 0x20, 'target_format_mask': 0x04},
         '386290fdca79b39c': {'shader_flag_mask': 0x80, 'depth_word_mask': 0x20, 'target_format_mask': 0x04},
         'eeaa5a2b8eeae89d': {'shader_flag_mask': 0x80, 'depth_word_mask': 0x20, 'target_format_mask': 0x08}}
# The calls of the flush, in order, by its digest ('report': the runtime's report of a shader it refuses).
FIRST = ('control', 'list', 'make_room', 'list', 'cache', 'copy', 'cache', 'list', 'copy', 'make_room', 'make_room')
TAIL = ('control', 'report', 'list', 'make_room', 'report') + FIRST[3:]
COPY = ('reserve', 'memory_copy', 'write_back', 'link', 'patch')
NAMED = (('command_cursor', 1), ('command_limit', 1), ('command_end', 1), ('stream_stride', 3), ('shader_stream_stride', 3),
         ('vertex_shader', 1), ('pixel_shader', 1), ('index_buffer', 1), ('tiling_flags', 1), ('tiling_options', 1),
         ('query_flags', 1), ('shader_flags', 1), ('depth_flags', 1), ('depth_control', 1), ('depth_word', 1),
         ('blend_flags', 1), ('mirror_2180', 3), ('color_info', 1), ('surfaces', 1), ('tile_bins', 2), ('resource_fence', 1),
         ('gpu_done_frame', 1))
DEVICE = 1024  # an offset above is the device's: the other structures here are smaller
CALL = re.compile(r'bl 0x([0-9a-f]{8})$')
TARGET = re.compile(r'0x([0-9a-f]{8})$')
OFFSET = re.compile(r'((?:lwz|stw|lbz|stb|lhz|sth|ld|std) r\d+,)(\d+)\((r\d+)\)$|(addi r\d+,r\d+,)(\d+)$')


class Refused(Exception):
    pass


def names_of(values):
    names = {}
    for field, words in NAMED:
        if field in values or field + '[0]' in values:
            at = values.get(field, values.get(field + '[0]'))
            for i in range(words):
                names.setdefault(at + 4 * i, field + ('+%d' % (4 * i) if i else ''))
    if 'depth_control' in values:
        names.setdefault(values['depth_control'] + 32, 'depth_control+32')  # the interpolation control's mirror
    return names


def addresses(asm):
    """{index: address} of the instructions that finish an address `lis` began, {index} of those `lis`."""
    ends, starts = {}, set()
    for i, ins in enumerate(asm):
        m = re.match(r'lis (r\d+),(-?\d+)$', ins)
        if not m:
            continue
        reg, high = m.group(1), int(m.group(2))
        for j in range(i + 1, len(asm)):
            use = (re.match(r'addi r\d+,%s,(-?\d+)$' % reg, asm[j]) or re.match(r'lwz r\d+,(-?\d+)\(%s\)$' % reg, asm[j]))
            if use:
                ends[j] = ((high << 16) + int(use.group(1))) & 0xFFFFFFFF
                starts.add(i)
            elif not re.match(r'(?!st|cmp)\w+\.? %s,' % reg, asm[j]):
                continue
            if re.match(r'(?!st|cmp)\w+\.? %s,' % reg, asm[j]):
                break
    return ends, starts


def normal(address, asm, names):
    """(the instructions without the title's places, [call targets], [unnamed device offsets], [addresses])."""
    out, calls, unnamed, tables = [], [], [], []
    ends, starts = addresses(asm)
    for i, ins in enumerate(asm):
        m = CALL.match(ins)
        if m and i > 1:
            calls.append(int(m.group(1), 16))
            out.append('call')
            continue
        m = TARGET.search(ins)
        if m:
            at = int(m.group(1), 16)
            inside = address <= at < address + 4 * len(asm)
            out.append(ins[:m.start()] + ('@%d' % ((at - address) // 4) if inside else 'frame'))
            continue
        if i in starts:
            out.append(re.sub(r',-?\d+$', ',ADDRESS', ins))
            continue
        if i in ends:
            tables.append(ends[i])
            out.append(re.sub(r'-?\d+(?=\(r\d+\)$|$)', 'ADDRESS', ins))
            continue
        m = OFFSET.match(ins)
        if m and int(m.group(2) or m.group(5)) >= DEVICE:
            at = int(m.group(2) or m.group(5))
            if at not in names and at not in unnamed:
                unnamed.append(at)
            name = names.get(at) or '?%d' % unnamed.index(at)
            out.append(m.group(1) + name + '(%s)' % m.group(3) if m.group(1) else m.group(4) + name)
            continue
        out.append(ins)
    return out, calls, unnamed, tables


def digest(lines):
    return hashlib.sha256('\n'.join(lines).encode('ascii')).hexdigest()[:16]


def is_flush(asm):
    """The dirty bits 19 and 20 tested, the tiles' bin masks and an IM_LOAD's shader type written: no other does all."""
    return (len(asm) > 300 and any(re.match(r'rlwinm r\d+,r\d+,0,11,12$', s) for s in asm)
            and sum(1 for s in asm if re.match(r'ori r\d+,r\d+,21845$', s)) == 1
            and any(re.match(r'ori r\d+,r\d+,8576$', s) for s in asm))


def read_build(address, functions, names, learn=None):
    """The build whose flush is at `address`: {'function', 'tail', 'hold', 'hold_state', 'list', 'copy',
    'link', 'swizzles', 'sizes', 'fields': {field: offset}, 'masks': {field: bit}}; `functions`: {address: instructions}."""
    found, roles = {}, {}

    def one(part, at):
        if at not in functions:
            raise Refused('%s sub_%08X is not in the D3D functions' % (part, at))
        lines, calls, unnamed, tables = normal(at, functions[at], names)
        shape = digest([part] + lines)
        if learn is not None:
            learn.append((part, at, shape, unnamed, len(calls)))
        known = SHAPES.get(part, {}).get(shape)
        if known is None:
            raise Refused('%s sub_%08X: a shape not tested (%s)' % (part, at, shape))
        if len(known) != len(unnamed):
            raise Refused('%s sub_%08X: %d offsets with no name, not %d' % (part, at, len(unnamed), len(known)))
        for role, offset in zip(known, unnamed):
            if roles.setdefault(role, offset) != offset:
                raise Refused('%s at two offsets: %d and %d' % (role, roles[role], offset))
        return calls, tables

    def slots(part, order, calls):
        if len(order) != len(calls):
            raise Refused('%d calls in the %s, not %d' % (len(calls), part, len(order)))
        for slot, target in zip(order, calls):
            if found.setdefault(slot, target) != target:
                raise Refused('%s at two addresses: %08X, %08X' % (slot, found[slot], target))

    tail = sum(1 for s in functions[address] if s == 'li r3,245') == 2
    failed = None
    try:
        one('flush', address)
    except Refused as e:
        if learn is None:
            raise
        failed = e
    slots('flush', TAIL if tail else FIRST, normal(address, functions[address], names)[1])
    if learn is not None:
        slots('copy', COPY, normal(found['copy'], functions[found['copy']], names)[1])
        for part in ('control', 'list', 'cache', 'copy', 'patch'):
            try:
                one(part, found[part])
            except Refused as e:
                failed = failed or e
        if failed:
            raise failed
    for part in ('control', 'list'):
        slots(part, ('make_room',), one(part, found[part])[0])
    slots('cache', ('patch',), one('cache', found['cache'])[0])
    slots('copy', COPY, one('copy', found['copy'])[0])
    calls, tables = one('patch', found['patch'])
    slots('patch', ('memory_copy',), calls)
    if len(tables) != 2:
        raise Refused('the patch has %d tables, not 2' % len(tables))
    link = {found['link']: functions.get(found['link'], [])}
    for i in link[found['link']][2:]:
        m = CALL.match(i)
        if m:
            link[int(m.group(1), 16)] = functions.get(int(m.group(1), 16), [])
    try:
        build = d3d_link_shaders.recognise_in(link)
    except d3d_link_shaders.Unrecognised as e:
        raise Refused(str(e))
    if not build or build['function'] != found['link']:
        raise Refused('sub_%08X is no LinkShaders' % found['link'])
    if (build['no_link_byte'] or 8, build['counts'], build['outputs']) != (8, 20, 9):
        raise Refused('sub_%08X: a link of another form' % found['link'])
    return {'function': address, 'tail': tail, 'hold': roles.get('hold', 0), 'hold_state': roles.get('hold_state', 0),
            'control': found['control'], 'cache': found['cache'], 'patch': found['patch'],
            'list': found['list'], 'copy': found['copy'], 'link': found['link'], 'link_first': build['first'],
            'masks': MASKS[digest(['flush'] + normal(address, functions[address], names)[0])], 'swizzles': tables[0], 'sizes': tables[1], 'fields': {f: roles[f] for f in FIELDS if f in roles}}


def recognise(bodies, values, learn=None):
    """(the build or None, [(address, reason)] refused); `bodies`: {name: instructions} of the title's D3D functions,
    `values`: {field: value} of its layout."""
    functions = {int(n[-8:], 16): a for n, a in bodies.items()}
    names, builds, refused = names_of({f: v for f, v in values.items() if f not in FIELDS}), [], []
    for address in sorted(a for a, asm in functions.items() if is_flush(asm)):
        try:
            build = read_build(address, functions, names, learn)
        except Refused as e:
            refused.append((address, str(e)))
            continue
        own = dict(build['fields'], **build['masks'])
        moved = [f for f, v in sorted(own.items()) if values.get(f, v) != v]
        if moved:
            refused.append((address, '%s: %d in the layout, %d here' % (moved[0], values[moved[0]], own[moved[0]])))
            continue
        builds.append(build)
    if len(builds) > 1:
        return None, refused + [(b['function'], 'one of %d flushes' % len(builds)) for b in builds]
    return (builds[0] if builds else None), refused


def read(bodies, values):
    """{field: (value, evidence, functions)} for tools/d3d_layout_map.py."""
    build, _ = recognise(bodies, values)
    hows = {'shader_interpolation': 'the word the shader flush keeps the tiles\' interpolation control in',
            'color_control': 'the word whose bit 3 the shader flush tests for the tiles\' interpolation'}
    return {f: (v, hows[f], ['sub_%08X' % build['function']]) for f, v in build['fields'].items()} if build else {}


def handler(build):
    if not build['tail']:
        return 'FlushShadersOrOriginal'
    return 'FlushShadersWith<%d, %d>' % (build['hold'], build['hold_state'])


def main():
    args = sys.argv[1:]
    learn = [] if args[:1] == ['--learn'] else None
    if learn is not None:
        args = args[1:]
    if not args:
        sys.exit(__doc__)
    from d3d_texture_models import folders
    for title in args:
        values = d3d_draw_helpers.values_of(title)
        for generated in folders(title):
            build, refused = recognise(d3d_draw_helpers.title_bodies(title, generated.name), values, learn)
            where = '%s %s' % (title, generated.name)
            for part, at, shape, unnamed, calls in learn or ():
                print('%s %s sub_%08X %s %s, %d calls' % (where, part, at, shape, unnamed, calls))
            if learn:
                learn.clear()
            for address, reason in refused:
                print('%s sub_%08X: refused: %s' % (where, address, reason))
            if build:
                print('%s: ANY360_D3D_BIND(%08X, %s)' % (where, build['function'], handler(build)))
                print('  rt.constant_list = &sub_%08X;\n  rt.fetch_swizzles = 0x%08Xu;\n  rt.fetch_sizes = 0x%08Xu;' % (
                    build['list'], build['swizzles'], build['sizes']))
    return 0


if __name__ == '__main__':
    sys.exit(main())
