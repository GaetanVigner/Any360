#!/usr/bin/env python3
"""tools/d3d_setter_check.py on setters written here: the same function elsewhere in the device is the same, a bit or a
dirty bit of its own is not, an offset no field covers is listed.

    python tools/test_d3d_setter_check.py
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import d3d_dirty  # noqa: E402
import d3d_layout_map as lm  # noqa: E402
import d3d_setter_check as check  # noqa: E402

REFERENCE = lm.layout_defaults()
SHIFT = 20000


def sampler(fetch, dirty_word, dirty_base, bit=10):
    """A sampler setter: a field of the stage's fetch constant and the stage's dirty bit."""
    return ['mulli r11,r4,24', 'add r11,r11,r3', f'addi r11,r11,{fetch}', 'lwz r10,0(r11)',
            f'rlwimi r10,r5,{bit},19,21', 'stw r10,0(r11)', f'addi r9,r4,{dirty_base}', 'li r7,1', 'clrldi r9,r9,32',
            'rldicr r7,r7,63,63', f'ld r11,{dirty_word}(r3)', 'srd r9,r7,r9', 'or r11,r9,r11',
            f'std r11,{dirty_word}(r3)', 'blr']


def state(offset, shift=3):
    """A render state: one bit of a word and its dirty bit."""
    return [f'lwz r11,{offset}(r3)', f'rlwimi r11,r4,{shift},28,28', f'stw r11,{offset}(r3)', 'ld r11,16(r3)',
            'ori r11,r11,512', 'std r11,16(r3)', 'blr']


def side(fields, **bodies):
    return check.Side({f'sub_{name}': asm for name, asm in bodies.items()}, fields, REFERENCE)


def moved(*fields, **groups):
    """A title's layout: the reference's with these fields SHIFT bytes on and these dirty groups elsewhere
    (its others unread then)."""
    out = dict(REFERENCE)
    for f in fields:
        out[f] += SHIFT
    for i, group in enumerate(d3d_dirty.GROUPS):
        if groups:
            del out[f'dirty_word[{i}]'], out[f'dirty_top[{i}]']
        if group[0] in groups:
            out[f'dirty_word[{i}]'], out[f'dirty_top[{i}]'] = groups[group[0]]
    return out


class SetterCheck(unittest.TestCase):
    def verdict(self, title, reference):
        return check.compare(title, 'sub_82000000', reference, 'sub_83000000')

    def setUp(self):
        self.fetch, self.color = REFERENCE['fetch_constants'], REFERENCE['color_control']
        self.stage = next(g for g in d3d_dirty.GROUPS if g[0] == 'stage')
        self.sampler = side(REFERENCE, **{'83000000': sampler(self.fetch, self.stage[1], 63 - self.stage[2])})
        self.state = side(REFERENCE, **{'83000000': state(self.color)})

    def test_moved(self):
        title = side(moved('fetch_constants', stage=(16, 43)), **{'82000000': sampler(self.fetch + SHIFT, 16, 20)})
        self.assertEqual(self.verdict(title, self.sampler), ('same', '', []))
        title = side(moved('color_control'), **{'82000000': state(self.color + SHIFT)})
        self.assertEqual(self.verdict(title, self.state), ('same', '', []))

    def test_dirty_bit_elsewhere(self):
        title = side(moved('fetch_constants'), **{'82000000': sampler(self.fetch + SHIFT, 16, 20)})
        verdict, why, _ = self.verdict(title, self.sampler)
        self.assertEqual(verdict, 'different')
        self.assertIn('dirty bits', why)

    def test_other_bit(self):
        title = side(REFERENCE, **{'82000000': state(self.color, 2)})
        self.assertEqual(self.verdict(title, self.state)[0], 'different')

    def test_unread(self):
        layout = moved('color_control')
        del layout['color_control']
        title = side(layout, **{'82000000': state(self.color + SHIFT)})
        self.assertEqual(self.verdict(title, self.state)[::2], ('undecided', [self.color + SHIFT]))

    def test_not_followed(self):
        title = side(REFERENCE, **{'82000000': ['mflr r12', 'bl 0x82001000', 'bl 0x82002000', 'blr']})
        self.assertEqual(self.verdict(title, self.state)[0], 'undecided')


if __name__ == '__main__':
    unittest.main()
