#!/usr/bin/env python3
"""C++ from the titles' D3D device layouts (titles/<title>/d3d_layout.json, tools/d3d_layout_map.py).

    python tools/d3d_layout_header.py <title> --out <title repository>/src/d3d_layout.h
    python tools/d3d_layout_header.py --tests            (layer/xdk/tests/d3d_title_layouts.inc and
                                                          d3d_title_binding_layouts.inc, every title)

The title's header defines the layout its binding passes to any360::host::rexglue::xdk::SetD3dLayout before its
first D3D call. A field the evidence did not read is 0xFFFFFFFF there: an offset no device holds, so that a native
reading it declines on its plain-memory check or fails loudly instead of using another runtime's value; the natives
that read such fields are not bound in the title.

The tests' file lists every title's layout for xdk_d3d_state_tests, which runs its layout-parameterized cases on each.
There an unread field keeps the default (the cases need some offset; the natives and their models read the same one).
The binding file has each title's layout as its header sets it (unread fields 0xFFFFFFFF), for the tests that check the
natives a title binds take calls on its own device (xdk_d3d_state_tests' TestTitleBindings).
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_dirty  # noqa: E402
import d3d_allocator  # noqa: E402
import d3d_draw_up  # noqa: E402
import d3d_layout_code  # noqa: E402
import d3d_layout_map  # noqa: E402

# any360::xdk::kD3dLayoutVersion: the version of D3dLayout the header is made for.
LAYOUT_VERSION = 1
UNKNOWN = 0xFFFFFFFF
REFERENCE = 'crackdown'
FRAMES = ('texture_record', 'stream_record', 'stream_offset')  # values, not offsets


def load(title, titles=ROOT / 'titles'):
    """The title's layout; a field added to D3dLayout since it was read is unread. No layout: every field is."""
    path = Path(titles) / title / 'd3d_layout.json'
    data = json.loads(path.read_text(encoding='utf-8')) if path.exists() else {'fields': {}, 'unknown': []}
    for field, value in d3d_layout_map.layout_defaults().items():
        if field not in data['fields'] and field not in data['unknown'] and field not in d3d_layout_map.HEADER:
            data['unknown'].append(field)
            data.setdefault('unknown_reference', {})[field] = value
    return data


def variant(data):
    """D3dLayout::variant of a title: its own fields (1); 2 when a group of dirty bits is moved or not read, or a dirty
    word itself: the natives then use the groups' own places only; the flag bytes' bits given (4); 8 when one of them is
    moved or not read."""
    groups = {f: e for f, e in data['fields'].items() if f.startswith(('dirty_word[', 'dirty_top['))}
    moved = any(e['value'] != e['reference'] for e in groups.values())
    words = all(f in data['fields'] for f in ('state_dirty', 'fetch_dirty', 'constant_dirty'))
    bits = [data['fields'].get(f) for f in d3d_layout_map.BITS]
    return (5 | (2 if moved or not words or len(groups) < 2 * len(d3d_dirty.GROUPS) else 0)
            | (8 if any(e is None or e['value'] != e['reference'] for e in bits) else 0))


def assignments(data, unknown_value, indent):
    lines = [f'{indent}l.variant = {variant(data)}u;']
    lines += [f'{indent}l.{field} = {entry["value"]}u;' for field, entry in data['fields'].items()]
    if unknown_value is not None:
        lines += [f'{indent}l.{field} = 0x{unknown_value:X}u;' for field in data['unknown']]
    return lines


def draw_up(generated):
    """(the header's declaration, its lines) of how DrawVerticesUP ends in the generated folder (tools/d3d_draw_up.py)
    and of the pair its BeginVertices takes room through (tools/d3d_allocator.py)."""
    try:
        form = d3d_draw_up.title_form(generated) if generated else None
        why = 'not one function of a form read' if generated else 'made without --generated'
    except ValueError as e:
        form, why = None, str(e)
    if form is None:
        return '', f'  // DrawVerticesUP: how it ends is unread ({why}).'
    called = '' if form.tail is None or form.empty else (
        f'\nextern "C" void sub_{form.tail}(PPCContext& __restrict ctx, uint8_t* base);\n')
    pair = d3d_allocator.allocator(generated, form.begin)
    return called, (f'  l.draw_up = {d3d_draw_up.expression(form)};'
                    + (f'\n  l.allocator = {d3d_allocator.expression(pair)};' if pair else ''))


def title_header(title, titles=ROOT / 'titles', generated=None):
    """`generated`: the title's generated folder, for what is read from its code each time (DrawVerticesUP's end)."""
    data = load(title, titles)
    called, draws = draw_up(generated)
    missing = '' if data['fields'] else f'''
#warning "Any360 has no titles/{title}/d3d_layout.json: the D3D natives that read the device are off, the title's own \
code runs (correct, slower). In the Any360 checkout: python -I tools/d3d_layout_map.py {title} --out \
titles/{title}/d3d_layout.json"
'''
    body = '\n'.join(assignments(data, UNKNOWN, '  '))
    unknown = ', '.join(data['unknown']) or 'none'
    return f'''// Generated by Any360's tools/d3d_layout_header.py from titles/{title}/d3d_layout.json: the D3D device layout of
// this title's runtime (any360::xdk::D3dLayout), each field read from the runtime's own code against the reference's
// (tools/d3d_layout_map.py). A native that needs an unread field declines, and any360_check_binds warns of its
// binding. Unread fields (0xFFFFFFFF): {unknown}.
#pragma once

#include "any360/xdk/d3d_state.h"
{missing}{called}
namespace {title}_d3d {{

inline const any360::xdk::D3dTitleLayout<{LAYOUT_VERSION}> kLayout = [] {{
  any360::xdk::D3dTitleLayout<{LAYOUT_VERSION}> l;
{body}
{draws}
  return l;
}}();

}}  // namespace {title}_d3d
'''


def test_values(data):
    """Each unread device field at its reference value moved as the nearest read field at or below it moved (as
    the one above when that is a read field's place, past the device's first words): the tests need offsets that do not overlap the title's read fields."""
    dirty = ('dirty_word[', 'dirty_top[')
    read = sorted((e['reference'], e['value']) for f, e in data['fields'].items()
                  if not f.startswith(dirty) and e['reference'] < 0x80000000 and e['value'] < 0x80000000)
    taken = {value for _, value in read}
    out = {}
    for field, v in data.get('unknown_reference', {}).items():
        if field.endswith('_mask') or field.startswith(dirty) or field in FRAMES or field in d3d_layout_map.VALUES:
            continue
        below = [r for r in read if r[0] <= v]
        if v < 0x80000000 and below:
            shift = below[-1][1] - below[-1][0]
            if field == 'clip_planes':
                shift -= shift % 16  # the runtime finds a plane as (index + clip_planes / 16) << 4: kept on 16 bytes
            above = [r for r in read if r[0] > v]
            if v >= 1024 and v + shift in taken and above:
                shift = above[0][1] - above[0][0]
            out[field] = v + shift
    return out


def tests_file():
    entries = []
    for path in sorted((ROOT / 'titles').glob('*/d3d_layout.json')):
        title = path.parent.name
        data = load(title)
        lines = assignments(data, None, '       ')
        lines += [f'       l.{field} = {value}u;' for field, value in test_values(data).items()]
        body = '\n'.join(lines)
        entries.append(f'    {{"{title}", [] {{\n       xdk::D3dLayout l;\n{body}\n       return l;\n     }}()}},')
    return ('// Generated by tools/d3d_layout_header.py --tests from titles/*/d3d_layout.json: each title\'s D3D device '
            'layout,\n// its unread fields at the default moved as the nearest read field below it moved (test data '
            'only: the cases\n// and their models read the same offsets).\n' + '\n'.join(entries) + '\n')


def binding_file():
    entries = []
    for path in sorted((ROOT / 'titles').glob('*/d3d_layout.json')):
        title = path.parent.name
        body = '\n'.join(assignments(load(title), UNKNOWN, '       '))
        entries.append(f'    {{"{title}", [] {{\n       xdk::D3dLayout l;\n{body}\n       return l;\n     }}()}},')
    return ('// Generated by tools/d3d_layout_header.py --tests from titles/*/d3d_layout.json: each title\'s D3D device '
            'layout as its\n// binding sets it (its header: unread fields 0xFFFFFFFF), for the tests of what a title '
            'binds on it.\n' + '\n'.join(entries) + '\n')


def check(title, titles, generated):
    """What keeps the title's layout from being used with the code of `generated`, or None. A title with no layout has
    nothing to check (its header has every field unread); the reference has no header."""
    if title == REFERENCE:
        return f'{title} is the reference: D3dLayout holds its values, a title of that name needs no d3d_layout.h.'
    path = Path(titles) / title / 'd3d_layout.json'
    if not path.exists():
        return None
    again = f'python -I tools/d3d_layout_map.py {title} --out titles/{title}/d3d_layout.json'
    code = json.loads(path.read_text(encoding='utf-8')).get('code')
    if not code:
        return f'{path} does not say which code it was read from. In the Any360 checkout: {again}'
    now = d3d_layout_code.digests([generated], code)
    changed = sorted(f for f in code if f in now and now[f] != code[f])
    absent = sorted(f for f in code if f not in now)
    if not changed and not absent:
        return None
    first = lambda names: ', '.join(names[:4]) + (', ...' if len(names) > 4 else '')
    said = ([f'{len(changed)} changed ({first(changed)})'] if changed else []) + (
        [f'{len(absent)} not there ({first(absent)})'] if absent else [])
    return (f"the code in {generated} is not the code {title}'s D3D layout was read from: of {len(code)} functions, "
            f"{', '.join(said)}. No header is written: its offsets could be wrong. " + (
                "Name the generated folder of the module that holds the title's D3D runtime."
                if len(absent) == len(code) else f'If the title changed, in the Any360 checkout: {again}'))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('title', nargs='?')
    ap.add_argument('--out')
    ap.add_argument('--generated', help="the title's generated folder: its code must be the layout's; DrawVerticesUP's end is read from it")
    ap.add_argument('--titles', default=str(ROOT / 'titles'))
    ap.add_argument('--tests', action='store_true')
    args = ap.parse_args()
    if args.tests:
        out = ROOT / 'layer/xdk/tests/d3d_title_layouts.inc'
        out.write_bytes(tests_file().encode('utf-8'))
        print(f'wrote {out}')
        out = ROOT / 'layer/xdk/tests/d3d_title_binding_layouts.inc'
        out.write_bytes(binding_file().encode('utf-8'))
        print(f'wrote {out}')
    if args.title:
        out = Path(args.out)
        wrong = check(args.title, args.titles, args.generated) if args.generated else None
        if wrong:
            if out.exists():
                out.unlink()
            sys.exit(f'any360_d3d_layout: {wrong}')
        if args.generated:
            out.parent.mkdir(parents=True, exist_ok=True)
        elif not (Path(args.titles) / args.title / 'd3d_layout.json').exists():
            sys.exit(f'{args.title}: no titles/{args.title}/d3d_layout.json')
        out.write_bytes(title_header(args.title, args.titles, args.generated).encode('utf-8'))
        print(f'wrote {args.out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
