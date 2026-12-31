#!/usr/bin/env python3
"""layer/cpu/tests/rexglue_statements.json: for each CPU mnemonic of the titles, one PowerPC word and the statements
ReXGlue's recompiler writes for it, as they stand in a title's generated code. It is what the instruction tests and
benchmark compare Any360's translation of the same word with (tools/instruction_bench.py). Nothing else of a title is in
the file: a word of one instruction and its statements.

A function's generated code names every instruction in a comment, in order, so the k-th one is the image's word at its
start + 4 * k; a function is read only when every label in it (loc_<address>) falls where that says, and a word is
taken only when the reference's encoding table (tools/ppc_encodings.py) names it as the comment does: a title's hand
patches add comments and statements of their own. Of a mnemonic's
occurrences in the first title that has it the first of the best kind is kept: registers all different, none of them
r0, r1 or r13 (the titles in the order given: those recompiled by the current ReXGlue first).

  python -I tools/rexglue_statements.py --sdk <sources> --title crackdown --title codbo ... --title mirrorsedge
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import ppc_encodings  # noqa: E402

OUT = ROOT / 'layer' / 'cpu' / 'tests' / 'rexglue_statements.json'
FUNCTION = re.compile(r'^DEFINE_REX_FUNC\(sub_([0-9A-F]{8})\) \{$')
LABEL = re.compile(r'^loc_([0-9A-F]{8}):')
COMMENT = re.compile(r'^\t// ([a-z][a-z0-9_.+-]*) ?(.*)$')
# Statements that leave the instruction or belong to the runtime, and the flush mode's changes, which the recompiler
# writes where the mode changes rather than for the instruction.
LEAVES = re.compile(r'\bgoto\b|\breturn\b|\bCALL\b|_CALL_|\bsub_|__imp__|REX_UNIMPLEMENTED|setjmp|switch|HandPatch|__builtin_(?:debug)?trap')
FLUSH = re.compile(r'^ctx\.fpscr\.(enable|disable)FlushMode\w*\(\);$')


def functions(folder):
    """(start address, [(mnemonic, operands, statements)]) of each function whose labels agree with its count."""
    for path in sorted(folder.glob('*_recomp.*.cpp')):
        start, rows, sound = None, [], True
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            m = FUNCTION.match(line)
            if m:
                start, rows, sound = int(m.group(1), 16), [], True
                continue
            if start is None:
                continue
            if line == '}':
                if sound:
                    yield start, rows
                start = None
                continue
            m = LABEL.match(line)
            if m:
                sound &= int(m.group(1), 16) == start + 4 * len(rows)
                continue
            m = COMMENT.match(line)
            if m:
                rows.append((m.group(1), m.group(2), []))
            elif rows and line.strip():
                rows[-1][2].append(line.strip())


def rank(operands):
    """0 for the best occurrence: every register named once, none of r0, r1 and r13."""
    registers = re.findall(r'\b(?:r|f|v|cr)\d+\b', operands)
    return (len(registers) - len(set(registers))) * 2 + any(r in ('r0', 'r1', 'r13') for r in registers)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--title', action='append', required=True)
    parser.add_argument('--sdk', type=Path, required=True, help="the reference SDK's sources")
    parser.add_argument('--out', type=Path, default=OUT)
    args = parser.parse_args()
    encodings, processor = ppc_encodings.load(args.sdk), ppc_encodings.dialect(args.sdk)
    best = {}
    for title in args.title:
        earlier = set(best)
        config = json.loads((ROOT / 'titles' / title / 'pipeline.json').read_text(encoding='utf-8'))
        image, base = Path(config['image']).read_bytes(), int(config['image_base'], 16)
        count = 0
        for start, rows in functions(Path(config['generated'])):
            count += 1
            for k, (mnemonic, operands, statements) in enumerate(rows):
                if mnemonic in earlier:
                    continue
                score = rank(operands)
                if mnemonic in best and best[mnemonic][0] <= score:
                    continue
                kept = [s for s in statements if not FLUSH.match(s)]
                if any(LEAVES.search(s) for s in kept):
                    continue
                offset = start + 4 * k - base
                word = int.from_bytes(image[offset:offset + 4], 'big')
                named = ppc_encodings.find(encodings, word, processor)
                if named is None or named.mnemonic != mnemonic:
                    continue
                best[mnemonic] = (score, {'word': f'{word:08X}', 'operands': operands, 'statements': kept})
        print(f'rexglue_statements: {title}: {count} functions, {len(best)} mnemonics')
    rows = ',\n'.join(f' {json.dumps(m)}: {json.dumps(best[m][1])}' for m in sorted(best))
    args.out.write_bytes(('{\n' + rows + '\n}\n').encode('utf-8'))


if __name__ == '__main__':
    main()
