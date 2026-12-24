#!/usr/bin/env python3
"""A title's XDK D3D runtime functions named after the reference titles' named ones, by their instructions.

    python tools/d3d_names_map.py <title> [--reference t1 t2 ...] [--out titles/<title>/d3d_names.json]

Each title's generated code is read as tools/shared_functions.py reads it (addresses masked, cut after the last
return); numbers are masked too, since the device's fields move from one XDK to another. A named function of a
reference title (titles/<reference>/d3d_names.json; by default every title that has one) is paired with a function of the title's D3D runtime range
(titles/<title>/modules.json) when their instructions are the same, or at least 85% the same (difflib's ratio) with
the next closest candidate 10 points behind; every reference's build of a name is tried (a name the references
have in several builds pairs with whichever the title has). Masked numbers leave sibling setters that differ only by
a field or a state number the same: tools/native_recognise.py tells them apart. A name paired with two functions, or a function with two names, is left
out. Writes address -> [name, the reference's description, how it was paired].
"""
import argparse
import difflib
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import shared_functions  # noqa: E402

NUMBER = re.compile(r'(?<![A-Za-z_])-?(0x[0-9a-fA-F]+|\d+)')


def masked(asm):
    return tuple(NUMBER.sub('N', line) for line in asm)


def d3d_ranges(modules):
    return [(int(m['start'], 16), int(m['end'], 16)) for m in modules if m['name'].startswith('XDK D3D runtime')]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('title')
    parser.add_argument('--reference', nargs='+')
    parser.add_argument('--out')
    args = parser.parse_args()

    if not args.reference:
        args.reference = sorted(p.parent.name for p in (ROOT / 'titles').glob('*/d3d_names.json')
                                if p.parent.name != args.title)
    bodies, _, modules = shared_functions.load(args.title)
    ranges = d3d_ranges(modules)
    if not ranges:
        sys.exit(f'titles/{args.title}/modules.json: no XDK D3D runtime range')
    candidates = {name: masked(asm) for name, asm in bodies.items()
                  if any(lo <= int(name[4:], 16) < hi for lo, hi in ranges) and asm}
    by_body = defaultdict(list)
    for name, body in candidates.items():
        by_body[body].append(name)

    named = defaultdict(list)  # D3D name -> [(reference body, description, reference)], one a reference build
    for reference in args.reference:
        path = ROOT / 'titles' / reference / 'd3d_names.json'
        if not path.exists():
            continue
        names = json.loads(path.read_text(encoding='utf-8'))
        ref_bodies, _, _ = shared_functions.load(reference)
        for address, value in names.items():
            if address.startswith('_'):
                continue
            body = ref_bodies.get('sub_' + address[2:].upper())
            if body and all(masked(body) != b for b, _, _ in named[value[0]]):
                named[value[0]].append((masked(body), value[1] if len(value) > 1 else '', reference))

    pairs = {}  # title function -> (name, description, how)
    taken = defaultdict(list)
    for name, builds in sorted(named.items()):
        exact = {}
        for body, description, reference in builds:
            same = by_body.get(body, [])
            if len(same) == 1:
                exact.setdefault(same[0], (description, reference))
        if len(exact) == 1:
            function, (description, reference) = next(iter(exact.items()))
            pairs[name] = (function, description, f'the same instructions as {reference}\'s')
            continue
        if exact or any(by_body.get(body) for body, _, _ in builds):
            continue
        scored = {}
        for body, description, reference in builds:
            for function, other in candidates.items():
                if abs(len(other) - len(body)) > max(8, len(body) // 5):
                    continue
                ratio = difflib.SequenceMatcher(None, body, other, autojunk=False).ratio()
                if ratio >= 0.75 and ratio > scored.get(function, (0,))[0]:
                    scored[function] = (ratio, description, reference)
        ranked = sorted(((r, f, d, ref) for f, (r, d, ref) in scored.items()), reverse=True)
        if ranked and ranked[0][0] >= 0.85 and (len(ranked) == 1 or ranked[0][0] - ranked[1][0] >= 0.10):
            ratio, function, description, reference = ranked[0]
            pairs[name] = (function, description, f'{ratio:.0%} the same as {reference}\'s')
    for name, (function, _, _) in pairs.items():
        taken[function].append(name)
    out = {'_comment': f'Names of {args.title}\'s XDK D3D runtime functions, matched to the named functions of '
                       f'{", ".join(args.reference)} by instructions with addresses and numbers masked '
                       '(tools/d3d_names_map.py): the same instructions, or at least 85% the same with the next '
                       'closest candidate 10 points behind; a name matched to two functions, or a function to two '
                       'names, left out. Address -> [name, description, how it was matched].'}
    for name, (function, description, how) in sorted(pairs.items(), key=lambda kv: kv[1][0]):
        if len(taken[function]) == 1:
            out['0x' + function[4:]] = [name, description, how]
    # Entries read by hand in the title's own code (their third field starts with "read") are kept as they are.
    previous = Path(args.out) if args.out else None
    if previous and previous.exists():
        for address, value in json.loads(previous.read_text(encoding='utf-8')).items():
            if not address.startswith('_') and len(value) > 2 and value[2].startswith('read'):
                out[address] = value
        out = {k: out[k] for k in ['_comment'] + sorted(k for k in out if k != '_comment')}
    text = json.dumps(out, indent=1, ensure_ascii=False) + '\n'
    if args.out:
        Path(args.out).write_text(text, encoding='utf-8')
    print(f'{args.title}: {len(out) - 1} D3D functions named of {len(named)} reference names, '
          f'{len(candidates)} functions in its D3D range')
    if not args.out:
        print(text)


if __name__ == '__main__':
    main()
