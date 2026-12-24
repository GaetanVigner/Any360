#!/usr/bin/env python3
"""The bits of the device's flag bytes (D3dLayout's `_mask` values and query_pending), read in a title's own D3D code.

    python tools/d3d_flag_bits.py <title> [<title> ...]

Four bytes of the device hold flags (the reference's +10812 to +10815). Builds of the runtime keep a flag at another bit,
in the next byte, or test other flags in the same place, so a bit is taken by what the code does with it, never by its
place: each shape below is a sequence only one meaning has. A value is given when every function with its shape gives the
same; nothing otherwise. The offsets come from the title's layout.
"""
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_dirty  # noqa: E402

BYTES = ('tiling_flags', 'query_flags', 'depth_flags', 'tiling_options')
FIELDS = ('tiled_mask', 'tiled_match_mask', 'query_mask', 'no_query_mask', 'query_options_mask', 'query_pending',
          'tiling_options_mask', 'tiling_whole_mask', 'recording_mask', 'depth_word_mask', 'target_format_mask',
          'direct_scratch_mask', 'no_segment_mask')


def tested(ins):
    """(register, bit) of an instruction that tests one bit of a byte loaded in the register."""
    p = ins.replace(',', ' ').split()
    if p[0] == 'rlwinm.' and p[3] == '0':
        mask = d3d_dirty.mask32(int(p[4]), int(p[5])) & 0xFF
    elif p[0] == 'clrlwi.':
        mask = (0xFFFFFFFF >> int(p[3])) & 0xFF
    else:
        return None, None
    return (p[2], mask) if mask and mask & (mask - 1) == 0 else (None, None)


def inserted(ins, register):
    """The bit a rlwimi puts in the byte in `register`, or None."""
    m = re.match(rf'rlwimi {register},r\d+,\d+,(\d+),(\d+)$', ins)
    return 1 << (31 - int(m.group(1))) if m and m.group(1) == m.group(2) and int(m.group(1)) >= 24 else None


def shapes(asm, at):
    """{field: {values}} of one function; `at`: the title's offsets, a field it has not read left out."""
    out = defaultdict(set)
    count = len(asm)

    def load(i, field, op='lbz'):
        if i >= count or at.get(field) is None:
            return None
        m = re.match(rf'{op} (r\d+),{at[field]}\((r\d+)\)$', asm[i])
        return m.group(1) if m and m.group(2) != 'r1' else None

    def touches(i, j, field):
        return at.get(field) is not None and any(f',{at[field]}(' in s for s in asm[i:j])

    def test_after(i, field):
        r = load(i, field)
        if r is None or i + 1 >= count:
            return None
        register, bit = tested(asm[i + 1])
        return bit if register == r else None

    bracket = False
    for i in range(count):
        # Tiled when one bit is on, or another and the bound surfaces are the recorded ones.
        r = load(i, 'tiling_flags')
        if r:
            tests = [(j, tested(asm[j])[1]) for j in range(i + 1, min(i + 22, count)) if tested(asm[j])[0] == r]
            for (_, first), (j, second) in zip(tests, tests[1:]):
                if touches(j + 1, j + 7, 'surfaces') and touches(j + 1, j + 7, 'tiled_surfaces'):
                    out['tiled_mask'].add(first)
                    out['tiled_match_mask'].add(second)
        # The whole rect for bin 1: the options' bit, then at once a bit of the flags that is not "tiled".
        options = test_after(i, 'tiling_options')
        if options and i + 2 < count and asm[i + 2].startswith('beq'):
            whole = test_after(i + 3, 'tiling_flags')
            if whole:
                out['tiling_options_mask'].add(options)
                out['tiling_whole_mask'].add(whole)
        # Recorded: tested once the tiled recording's word is found 0.
        if load(i, 'tiled_recording', 'lwz') and i + 3 < count and asm[i + 1].startswith('cmpl') and asm[i + 2].startswith('bne'):
            bit = test_after(i + 3, 'tiling_flags')
            if bit:
                out['recording_mask'].add(bit)
        # The kick's wait on the fence before the last: the query byte's bit tested, then the segments' counter.
        bit = test_after(i, 'query_flags')
        if bit and touches(i + 2, i + 5, 'segment_counter') and any(
                s == f'ori {r2},{r2},{bit}' for s in asm[i:i + 20] for r2 in re.findall(r'^ori (r\d+),', s)):
            out['direct_scratch_mask'].add(bit)
        # The segment's close: the open segment's start loaded beside a test of the query byte.
        r = load(i, 'query_flags')
        if r and load(i + 1, 'segment_start', 'lwz') and i + 2 < count and tested(asm[i + 2])[0] == r:
            out['no_segment_mask'].add(tested(asm[i + 2])[1])
        # The draws' predicated-query bit, put back in the flags after its tests, from the bin mask's word on.
        if load(i, 'bin_mask_set', 'lwz'):
            flags = options = None
            tests, option_tests, pending = set(), set(), set()
            for j in range(i + 1, min(i + 75, count)):
                flags = load(j, 'tiling_flags') or flags
                options = load(j, 'tiling_options') or options
                byte = re.match(r'lbz r\d+,(\d+)\(', asm[j])
                if byte and int(byte.group(1)) not in (at.get('tiling_flags'), at.get('tiling_options')):
                    pending.add(int(byte.group(1)))
                register, bit = tested(asm[j])
                if register and register == flags:
                    tests.add(bit)
                elif register and register == options:
                    option_tests.add(bit)
                query = flags and inserted(asm[j], flags)
                if query:
                    out['query'].add((query, frozenset(tests), frozenset(option_tests), frozenset(pending)))
                    bracket = True
                    break
    # The depth surface's word 32 bit 0 in the depth's byte, and the format's bit in the options: in the functions that
    # bind a surface, those that put the query bit back.
    for i in range(count if bracket else 0):
        r = load(i, 'depth_flags')
        for j in range(i + 1, min(i + 8, count)) if r else ():
            if inserted(asm[j], r):
                out['depth_word_mask'].add(inserted(asm[j], r))
        store = re.match(rf'stb (r\d+),{at.get("tiling_options")}\(', asm[i])
        m = re.match(rf'ori {store.group(1)},r\d+,(\d+)$', asm[i - 1]) if store and i else None
        if m:
            out['target_format_mask'].add(int(m.group(1)))
    return out


def offsets(fields):
    """The bytes' offsets with those the title's layout leaves unread placed beside the flags' (the four are one word)."""
    at = dict(fields)
    if at.get('tiling_flags') is not None:
        for i, name in enumerate(BYTES):
            if at.get(name) is None:
                at[name] = at['tiling_flags'] + i
    return at


def read(bodies, fields):
    """{field: (value, evidence, functions)} from a title's D3D functions; `fields`: {field: offset} of its layout."""
    at = offsets(fields)
    found = defaultdict(lambda: defaultdict(set))
    for name, asm in bodies.items():
        for field, values in shapes(asm, at).items():
            for value in values:
                found[field][value].add(name)
    out = {}

    def put(field, value, functions, how):
        out[field] = (value, f'{how}, in {len(functions)} function{"s" if len(functions) > 1 else ""}', sorted(functions)[:4])

    hows = {'tiled_mask': 'the flags tested before the bound surfaces are compared with the recorded ones',
            'tiled_match_mask': 'the flags tested before the bound surfaces are compared with the recorded ones',
            'tiling_options_mask': 'the options tested before the whole rect of a tiling',
            'recording_mask': 'the flags tested once no tiled recording is on',
            'direct_scratch_mask': "the kick's test and set of the query byte",
            'no_segment_mask': "the segment's close's test of the query byte",
            'depth_word_mask': "the depth surface's bit put in the depth byte"}
    for field, how in hows.items():
        if len(found[field]) == 1:
            (value, functions), = found[field].items()
            put(field, value, functions, how)
    tiled = out.get('tiled_mask', (None,))[0]
    whole = {v: f for v, f in found['tiling_whole_mask'].items() if v != tiled}
    if tiled and len(whole) == 1:
        (value, functions), = whole.items()
        put('tiling_whole_mask', value, functions, 'the flags tested after the options for the whole rect')
    if len(found['query']) == 1 and tiled and 'tiled_match_mask' in out:
        ((query, tests, options, pending), functions), = found['query'].items()
        blocking = set(tests) - {tiled, out['tiled_match_mask'][0]}
        places = [at.get('tiling_pending[0]'), at.get('tiling_pending[1]')]
        reads = 2 if len(pending) == 2 else 1 if pending == {places[1]} else 0 if not pending else None
        if reads == 2 and any(p is not None and p not in pending for p in places):
            reads = None
        if blocking and len(options) <= 1 and reads is not None and len(tests) == len(blocking) + 2 and len(functions) >= 2:
            how = 'the tests before the predicated-query bit'
            put('query_mask', query, functions, how)
            put('no_query_mask', sum(blocking), functions, how)
            put('query_options_mask', next(iter(options), 0), functions, how)
            put('query_pending', reads, functions, how)
            formats = found['target_format_mask']
            if len(formats) == 1:
                (value, names), = formats.items()
                put('target_format_mask', value, names, "the options' bit set for a target's format")
            elif not formats:
                put('target_format_mask', 0, functions, 'no bit of the options set where a surface is bound')
    return out


def main():
    import d3d_layout_map
    for title in sys.argv[1:]:
        bodies = d3d_layout_map.raw_bodies(title)
        ranges = d3d_layout_map.d3d_range(title)
        path = ROOT / 'titles' / title / 'd3d_layout.json'
        fields = ({f: d['value'] for f, d in json.loads(path.read_text(encoding='utf-8'))['fields'].items()} if path.exists()
                  else d3d_layout_map.layout_defaults())
        found = read({n: a for n, a in bodies.items() if d3d_layout_map.in_ranges(n, ranges)}, fields)
        print(f'{title}: {len(found)} of {len(FIELDS)}')
        for field in FIELDS:
            print(f'  {field}: ' + (f'0x{found[field][0]:X}  [{found[field][1]}: {", ".join(found[field][2])}]' if field in found
                                    else 'not read'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
