"""The parts of one end-to-end run add up to the whole: every part of cpu_e2e_tests (part=<k>/<n>) wrote how many
functions left blocks after the plain states and how many it aimed states at (counts=<file>); each part must have seen
the same number, and the parts together must have aimed at every one of them.

  python -I tools/cpu_e2e_parts.py <counts file of part 0> <counts file of part 1> ...
"""
import sys
from pathlib import Path


def check(files):
    """What is wrong with the parts' counts; an empty string when they add up."""
    seen = []
    for file in files:
        words = Path(file).read_text(encoding='utf-8').split() if Path(file).exists() else []
        if len(words) != 4 or words[0] != 'left' or words[2] != 'aimed':
            return f'{file} holds no counts'
        seen.append((int(words[1]), int(words[3])))
    left = {part[0] for part in seen}
    if len(left) != 1:
        return f'the parts saw different functions left: {sorted(left)}'
    total, aimed = left.pop(), sum(part[1] for part in seen)
    return '' if aimed == total else f'the parts aimed at {aimed} of the {total} functions that left blocks'


if __name__ == '__main__':
    problem = check(sys.argv[1:])
    print(f'cpu_e2e_parts: {problem or f"{len(sys.argv) - 1} parts add up"}')
    sys.exit(1 if problem or len(sys.argv) < 2 else 0)
