#!/usr/bin/env python3
"""Every function of a title that holds a reservation instruction (lwarx, ldarx, stwcx., stdcx.), as a bind list.
Which word such an instruction reserves is computed when the title runs, so the functions that reserve the same words
are not told apart: the set that is bound together is all of them.

  python -I tools/cpu_reservation_list.py --title <title> --out titles/<title>/cpu_reservation.txt

The functions' starts come from the title's table (docs/data/functions-<title>.json, tools/inventory.py); a function's
instructions are those the translator finds from its start. Stops when a reservation instruction in an executable
section lies in none of them.
"""
import argparse
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from ppc.common import Unsupported  # noqa: E402
from ppc.flow import discover  # noqa: E402
from ppc.status_string import code_sections_at  # noqa: E402

IMAGE_BASE = 0x82000000
RESERVATIONS = {20: 'lwarx', 84: 'ldarx', 150: 'stwcx.', 214: 'stdcx.'}


def is_reservation(word):
    return word >> 26 == 31 and (word >> 1) & 0x3FF in RESERVATIONS


def reservations(image, functions, sections, image_base=IMAGE_BASE):
    """(the functions holding a reservation instruction, the addresses of the reservation instructions of `sections`
    that no function holds). functions: {start: the addresses of its instructions}; sections: [(offset in the image,
    bytes)]."""
    holders, held = [], set()
    for address, instructions in sorted(functions.items()):
        own = [x for x in instructions if is_reservation(struct.unpack_from('>I', image, x - image_base)[0])]
        if own:
            holders.append(address)
            held.update(own)
    outside = []
    for offset, data in sections:
        for i, (word,) in enumerate(struct.iter_unpack('>I', data[:len(data) & ~3])):
            if is_reservation(word) and image_base + offset + 4 * i not in held:
                outside.append(image_base + offset + 4 * i)
    return holders, outside


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--title', required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    pipeline = json.loads((ROOT / 'titles' / args.title / 'pipeline.json').read_text(encoding='utf-8'))
    image = Path(pipeline['image']).read_bytes()
    table = json.loads((ROOT / 'docs' / 'data' / f'functions-{args.title}.json').read_text(encoding='utf-8'))
    sizes = {int(r[0], 16): int(r[1]) for r in table['rows']}
    functions = {}
    for start, count in sizes.items():
        try:
            functions[start] = discover(image, sizes, start)
        except Unsupported:
            functions[start] = range(start, start + 4 * count, 4)
    holders, outside = reservations(image, functions, code_sections_at(image))
    if outside:
        sys.exit(f'cpu_reservation_list: {len(outside)} reservation instructions in no function, the first at '
                 f'{outside[0]:08X}')
    lines = [f'# Every function of {args.title} with a reservation instruction (tools/cpu_reservation_list.py): the',
             '# functions that must be bound together. Nothing binds this list.'] + [f'{a:08X}' for a in holders]
    args.out.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(f'cpu_reservation_list: {len(holders)} functions of {args.title}')


if __name__ == '__main__':
    main()
