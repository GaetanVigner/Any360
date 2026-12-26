#!/usr/bin/env python3
"""The pair of words of the device through which a title's D3D runtime takes room in the command buffer
(any360::xdk::D3dAllocator, any360/xdk/d3d_state.h): a function's address at `at`, its context in the word after it.

Read from BeginVertices (the function DrawVerticesUP calls first, tools/d3d_draw_up.py) and the functions it calls:
  lwz r3,<at + 4>(device) / lwz rX,<at>(device) / li r4,1 / mtctr rX / bctrl
and, for the function that takes room in the open segment, from the functions that store a code address at `at`: the one
such address whose function calls nothing and reads the segment's two words (+152, +156). A runtime without that call has
no pair: it takes the room itself.

  python -I tools/d3d_allocator.py <generated>
Standard library only, Python 3.8.
"""
import collections
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_draw_up  # noqa: E402
import xaudio_bindings  # noqa: E402

Allocator = collections.namedtuple('Allocator', 'at segment')  # segment: the function's address, or None (not read)
CONTEXT = re.compile(r'lwz r3,(\d+)\((r\d+)\)$')


def called_through(body):
    """The offsets `at` of the pairs a listing calls through with r4 = 1."""
    out = set()
    for i, ins in enumerate(body):
        if ins != 'bctrl':
            continue
        before = body[max(0, i - 6):i]
        target = next((m.group(1) for x in before for m in [re.match(r'mtctr (r\d+)$', x)] if m), None)
        context = next((m for x in before for m in [CONTEXT.match(x)] if m), None)
        if target and context and 'li r4,1' in before:
            at = int(context.group(1)) - 4
            if 'lwz %s,%d(%s)' % (target, at, context.group(2)) in before:
                out.add(at)
    return out


def code_addresses(body):
    """The addresses a listing forms with lis and, at most three instructions later, addi on the same register."""
    out = set()
    for i, ins in enumerate(body):
        m = re.match(r'lis (r\d+),(-?\d+)$', ins)
        for later in body[i + 1:i + 4] if m else ():
            n = re.match(r'addi r\d+,%s,(-?\d+)$' % m.group(1), later)
            if n:
                out.add('%08X' % (((int(m.group(2)) << 16) + int(n.group(1))) & 0xFFFFFFFF))
                break
    return out


def takes_from_segment(body):
    return bool(body) and not any(re.match(r'bl |bctr', x) for x in body) and all(
        any(re.match(r'lwz r\d+,%d\(r\d+\)$' % at, x) for x in body) for at in (152, 156))


def storing(generated, at):
    """The listings of the folder's functions that store a register at offset `at`."""
    needle = re.compile(rb'// stw r\d+,%d\(r\d+\)' % at)
    for path in sorted(Path(generated).glob('*_recomp.*.cpp')):
        data = path.read_bytes()
        if not needle.search(data):
            continue
        text = data.decode('utf-8', errors='replace').replace('\r\n', '\n')
        starts = list(d3d_draw_up.DEFINE.finditer(text))
        for m, after in zip(starts, starts[1:] + [None]):
            body = d3d_draw_up.ASM.findall(text, m.end(), after.start() if after else len(text))
            if any(re.match(r'stw r\d+,%d\(r\d+\)$' % at, x) for x in body):
                yield body


def allocator(generated, begin=None):
    """The title's Allocator; None: it has no pair, or its BeginVertices is not read."""
    if begin is None:
        form = d3d_draw_up.title_form(generated)
        if form is None:
            return None
        begin = form.begin
    found = xaudio_bindings.functions_at(generated, {begin})
    first = d3d_draw_up.body_of(found, begin) or []
    called = {x[5:].upper() for x in first if re.match(r'bl 0x[0-9a-f]{8}$', x)}
    found = {**found, **xaudio_bindings.functions_at(generated, called)}
    pairs = set().union(*(called_through(d3d_draw_up.body_of(found, a) or []) for a in {begin} | called))
    if len(pairs) != 1:
        return None
    at, = pairs
    formed = set().union(*(code_addresses(body) for body in storing(generated, at)))
    bodies = xaudio_bindings.functions_at(generated, formed) if formed else {}
    segment = [a for a in sorted(formed) if takes_from_segment(d3d_draw_up.body_of(bodies, a))]
    return Allocator(at, segment[0] if len(segment) == 1 else None)


def expression(a):
    return '{%du, 0x%su}' % (a.at, a.segment or '0')


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    a = allocator(sys.argv[1])
    print('no pair read' if a is None else 'd3d_layout.h: l.allocator = %s;' % expression(a))
    return 0


if __name__ == '__main__':
    sys.exit(main())
