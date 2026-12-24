#!/usr/bin/env python3
"""Vector instructions of a title's ReXGlue-generated code that read a byte of a vector register after another lane of
that register was written by the same instruction.

The recompiled code keeps each instruction as a `// <mnemonic> <operands>` comment followed by its statements. Some
builders write vD one lane at a time (`ctx.v0.u8[15] = ...; ctx.v0.u8[7] = ...`) while still reading the sources; when
vD is also vA or vB, a later statement reads bytes an earlier one already overwrote, and the instruction computes
something else than the PowerPC's (vpkuhus vD,vD,vZero gave elements 4-7 as 0 in Burnout Paradise's VP6 decoder).
A statement may read back the lane it writes itself (`x = a; x |= b`); any other overlap is reported.

  python -I tools/vector_alias_check.py <generated folder>...        the instructions found, by mnemonic, with sites
  python -I tools/vector_alias_check.py --titles                     every title of titles/*/pipeline.json whose
                                                                     generated code is on this machine, against
                                                                     tools/vector_alias_pending.json; exit 1 on a site
                                                                     beyond it
"""
import argparse
import collections
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PENDING = ROOT / 'tools' / 'vector_alias_pending.json'
SIZE = {'u8': 1, 's8': 1, 'u16': 2, 's16': 2, 'u32': 4, 's32': 4, 'f32': 4, 'u64': 8, 's64': 8, 'f64': 8}
FIELDS = '|'.join(SIZE)
ACCESS = re.compile(r'ctx\.v(\d+)\.(%s)\[(\d+)\]' % FIELDS)
LHS = re.compile(r'^\s*ctx\.v(\d+)\.(%s)\[(\d+)\]\s*[|&^+\-]?=(?!=)(.*)$' % FIELDS)
LANE_WRITE = re.compile(r'^\tctx\.v\d+\.(?:%s)\[\d+\]\s*[|&^+\-]?=(?!=)' % FIELDS, re.M)
FUNCTION = re.compile(r'^DEFINE_REX_FUNC\((sub_[0-9A-Fa-f]+)\)', re.M)


def lanes(field, index):
    size = SIZE[field]
    return range(size * int(index), size * int(index) + size)


def overwritten_read(statements):
    """Whether a statement reads a byte of a vector register that an earlier statement wrote through another lane."""
    written = collections.defaultdict(dict)
    for line in statements:
        lhs = LHS.match(line)
        for reg, field, index in ACCESS.findall(lhs.group(4) if lhs else line):
            if any(written[reg].get(b, (field, index)) != (field, index) for b in lanes(field, index)):
                return True
        if lhs:
            for b in lanes(lhs.group(2), lhs.group(3)):
                written[lhs.group(1)][b] = (lhs.group(2), lhs.group(3))
    return False


def scan_text(text, sites):
    """Adds each instruction of a generated source with an overwritten read to sites: (function, mnemonic, operands)."""
    if not LANE_WRITE.search(text):
        return
    starts = [(m.start(), m.group(1)) for m in FUNCTION.finditer(text)]
    chunks = text.split('\n\t// ')
    position = len(chunks[0])
    function = None
    k = 0
    for chunk in chunks[1:]:
        position += 5
        while k < len(starts) and starts[k][0] <= position:
            function = starts[k][1]
            k += 1
        position += len(chunk)
        head, _, body = chunk.partition('\n')
        mnemonic, _, operands = head.partition(' ')
        if not mnemonic.startswith('v') or not LANE_WRITE.search('\n' + body):
            continue
        statements = []
        for line in body.split('\n'):
            if line.startswith('DEFINE_REX_FUNC') or line.startswith('}') or line.startswith('loc_'):
                break
            statements.append(line)
        if overwritten_read(statements):
            sites.append((function, mnemonic, operands.strip()))


def scan(folders):
    sites = []
    for folder in folders:
        for path in sorted(Path(folder).glob('*_recomp.*.cpp')):
            scan_text(path.read_text(encoding='utf-8', errors='replace'), sites)
    return sites


def title_folders():
    """Each title whose generated code is on this machine, with its generated folders."""
    found = {}
    for pipeline in sorted((ROOT / 'titles').glob('*/pipeline.json')):
        generated = json.loads(pipeline.read_text(encoding='utf-8')).get('generated')
        folders = [generated] if isinstance(generated, str) else list(generated or [])
        if folders and all(Path(f).is_dir() for f in folders):
            found[pipeline.parent.name] = folders
    return found


def compare(title, counts, expected):
    """(failed, line) for a title's sites by mnemonic against the most the pending file allows."""
    if any(n > expected.get(m, 0) for m, n in counts.items()):
        return True, f'vector_alias_check: {title}: {counts or "none"}; {PENDING.name} allows {expected or "none"}'
    if counts != expected:
        return False, (f'vector_alias_check: {title}: {counts or "none"}, fewer than {PENDING.name} allows '
                       f'({expected}): lower its entry')
    return False, f'vector_alias_check: {title}: {counts or "none"} (as expected)'


def check_titles():
    pending = json.loads(PENDING.read_text(encoding='utf-8'))['titles']
    failed = False
    for title, folders in title_folders().items():
        counts = dict(collections.Counter(m for _, m, _ in scan(folders)))
        title_failed, line = compare(title, counts, pending.get(title, {}).get('sites', {}))
        failed |= title_failed
        print(line)
    return failed


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('folders', nargs='*', type=Path)
    parser.add_argument('--titles', action='store_true')
    args = parser.parse_args()
    if args.titles:
        sys.exit(1 if check_titles() else 0)
    sites = scan(args.folders)
    print(dict(collections.Counter(m for _, m, _ in sites)) or 'none')
    for function, mnemonic, operands in sites:
        print(f'  {function} {mnemonic} {operands}')


if __name__ == '__main__':
    main()
