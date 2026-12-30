"""The translator before the split against after, a word at a time: every field of Instruction, or the Unsupported text.

  python -I diff_words.py <old ppc_translate.py> <new ppc_translate.py> [<image.bin> ...]

Words: for each primary opcode, each value of the low 11 bits under fixed and seeded operand draws; then every distinct
word of the images. Prints the counts; exit code 1 on the first differences."""
import importlib.util
import random
import struct
import sys

FIELDS = ('target', 'call', 'indirect', 'ends', 'fpu', 'table', 'mmio', 'vmx', 'mnemonic', 'operands', 'code')


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


old, new = load('old', sys.argv[1]), load('new', sys.argv[2])
from ppc.instruction import Instruction  # noqa: E402
assert old.COVERED_MNEMONICS == new.COVERED_MNEMONICS and old.COVERED.pattern == new.COVERED.pattern
assert old.HEADER == new.HEADER


def outcome(cls, error, word):
    try:
        i = cls(0x82001000, word)
    except error as e:
        return 'unsupported', str(e)
    return tuple(getattr(i, f) for f in FIELDS)


def compare(words, what):
    covered = different = n = 0
    for w in words:
        a, b = outcome(old.Instruction, old.Unsupported, w), outcome(Instruction, new.Unsupported, w)
        n += 1
        covered += a[0] != 'unsupported'
        if a != b:
            different += 1
            if different <= 5:
                print(f'{w:08X}\n  old {a}\n  new {b}')
    print(f'{what}: {n} words, {covered} translated, {n - covered} refused with the same text, {different} different')
    return different


def spr(n):
    return ((n & 31) << 5) | (n >> 5)


def synthetic():
    rng = random.Random(20261230)
    fixed = [(d << 10) | (a << 5) | b for d in (0, 1, 13, 20, 31) for a in (0, 1, 13, 31) for b in (0, 1, 31)]
    fixed += [(r << 10) | (r << 5) | r for r in (1, 2, 3, 13, 31)]
    fixed += [(d << 10) | spr(n) for d in (3, 13) for n in (1, 8, 9, 22, 256, 268, 269, 287, 1023)]
    for op in range(64):
        for low in range(2048):
            draws = {f for f in fixed} | {rng.getrandbits(15) for _ in range(24)}
            for f in sorted(draws):
                yield (op << 26) | (f << 11) | low


bad = compare(synthetic(), 'encodings')
seen = set()
for path in sys.argv[3:]:
    data = open(path, 'rb').read()
    data = data[:len(data) & ~3]
    words = {w for (w,) in struct.iter_unpack('>I', data)} - seen
    bad += compare(sorted(words), f'image {sys.argv.index(path) - 2}')
    seen |= words
sys.exit(bool(bad))
