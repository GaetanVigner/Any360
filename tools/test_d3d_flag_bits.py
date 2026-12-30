#!/usr/bin/env python3
"""Tests of tools/d3d_flag_bits.py: the shapes on functions written here, with the bits at other places; every title whose
generated code is on this machine gives what its layout holds, and the reference its defaults.

    python tools/test_d3d_flag_bits.py [--all]
Three titles, one of each form, and the reference; --all: every title (2 to 3 minutes).
"""
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_flag_bits as fb  # noqa: E402
import d3d_layout_map as lm  # noqa: E402

ALL = False

AT = {'tiling_flags': 100, 'tiling_pending[0]': 200, 'tiling_pending[1]': 210, 'surfaces': 300, 'tiled_surfaces': 340,
      'bin_mask_set': 400, 'segment_counter': 500, 'segment_start': 504, 'tiled_recording': 508}


def bit(mask):
    return 31 - mask.bit_length() + 1


def bind(query=2, blocking=(8,), option=0x40, pending=(200, 210), tiled=0x10, match=0x20, word=0x40, form=0):
    """A function that binds a surface: the tests, then the query bit put back."""
    asm = ['lwz r11,400(r31)', 'cmplwi cr6,r11,0', 'bne cr6,0x1', 'lbz r10,100(r31)']
    asm += [s for b in blocking for s in (f'rlwinm. r11,r10,0,{bit(b)},{bit(b)}', 'bne 0x1')]
    asm += [f'rlwinm. r11,r10,0,{bit(tiled)},{bit(tiled)}', 'beq 0x2', 'li r11,1', 'b 0x3',
            f'rlwinm. r11,r10,0,{bit(match)},{bit(match)}', 'beq 0x4', 'lwz r11,300(r31)', 'lwz r9,340(r31)']
    if option:
        asm += ['lbz r11,103(r31)', f'rlwinm. r11,r11,0,{bit(option)},{bit(option)}', 'bne 0x5']
    asm += [s for p in pending for s in (f'lbz r11,{p}(r31)', 'cmplwi r11,0', 'bne 0x1')]
    asm += ['li r10,1', 'lbz r9,100(r31)', f'rlwimi r9,r10,0,{bit(query)},{bit(query)}', 'stb r9,100(r31)']
    asm += ['lbz r10,102(r31)', f'rlwimi r10,r11,0,{bit(word)},{bit(word)}', 'stb r10,102(r31)']
    if form:
        asm += ['lbz r10,103(r31)', f'ori r11,r10,{form}', 'stb r11,103(r31)']
    return asm


# The segment's close and the kick; `order`: how a build's compiler placed the close's loads.
def close(mask, byte=101, start=504, cursor=40, order='start first'):
    test = f'rlwinm. r{{0}},r{{0}},0,{bit(mask)},{bit(mask)}'
    asm = {'start first': [f'lbz r11,{byte}(r31)', f'lwz r30,{start}(r31)', test.format(11), f'lwz r11,{cursor}(r31)',
                           'addi r28,r11,4'],
           'cursor first': [f'lbz r10,{byte}(r31)', f'lwz r11,{cursor}(r31)', f'lwz r30,{start}(r31)', test.format(10),
                            'addi r28,r11,4'],
           'test last': [f'lbz r10,{byte}(r3)', 'mr r31,r3', f'lwz r11,{cursor}(r3)', f'lwz r30,{start}(r3)',
                         'addi r28,r11,4', test.format(10)]}[order]
    return asm + ['bne 0x1', 'bl 0x2', 'mr r28,r3', 'addi r11,r28,31', 'rlwinm r11,r11,0,0,26', 'addi r10,r11,-4',
                  f'stw r11,{start}(r31)', f'stw r10,{cursor}(r31)']


def kick(mask, byte=101):
    return ['lwz r11,508(r31)', 'cmplwi cr6,r11,0', 'bne cr6,0x1', 'lbz r11,100(r31)', 'rlwinm. r11,r11,0,0,24', 'bne 0x1',
            f'lbz r11,{byte}(r31)', f'rlwinm. r11,r11,0,{bit(mask)},{bit(mask)}', 'bne 0x2', 'lwz r11,500(r31)', 'bl 0x3',
            f'lbz r11,{byte}(r31)', f'ori r11,r11,{mask}', f'stb r11,{byte}(r31)']


def values(bodies, at=AT, everywhere=None):
    return {f: v for f, (v, _, _) in fb.read(bodies, at, everywhere).items()}


class FlagBits(unittest.TestCase):
    def test_forms(self):
        """The reference's test of the query bit, the later builds' (two bits against it, one pending byte) and the one
        without options nor bytes."""
        got = values({'a': bind(), 'b': bind()})
        self.assertEqual([got[f] for f in ('tiled_mask', 'tiled_match_mask', 'query_mask', 'no_query_mask',
                                           'query_options_mask', 'query_pending', 'depth_word_mask', 'target_format_mask')],
                         [0x10, 0x20, 2, 8, 0x40, 2, 0x40, 0])
        got = values({n: bind(1, (8, 4), 0, (210,), word=0x20, form=4) for n in 'ab'})
        self.assertEqual([got[f] for f in ('query_mask', 'no_query_mask', 'query_options_mask', 'query_pending',
                                           'depth_word_mask', 'target_format_mask')], [1, 12, 0, 1, 0x20, 4])
        got = values({n: bind(2, (8,), 0, ()) for n in 'ab'})
        self.assertEqual([got[f] for f in ('query_options_mask', 'query_pending')], [0, 0])

    def test_nothing_without_agreement(self):
        got = values({'a': bind(), 'b': bind(query=1)})
        self.assertNotIn('query_mask', got)
        self.assertIn('tiled_mask', got)
        self.assertNotIn('query_mask', values({'a': bind()}))  # one function
        self.assertNotIn('query_mask', values({n: bind(pending=(200, 211)) for n in 'ab'}))  # another byte
        self.assertNotIn('tiled_mask', values({'a': bind(), 'b': bind(tiled=4)}))
        self.assertEqual(values({'a': bind()}, {}), {})

    def test_binders_placed_apart(self):
        self.assertIn('query_mask', values({}, AT, {'a': bind(), 'b': bind()}))
        self.assertNotIn('query_mask', values({}, AT, {'a': bind(), 'b': bind(query=1)}))
        self.assertEqual(values({'a': bind(), 'b': bind()}, AT, {'a': bind(), 'b': bind(), 'c': bind(query=1)})['query_mask'],
                         values({'a': bind(), 'b': bind()})['query_mask'])

    def test_the_other_shapes(self):
        rect = ['lbz r10,103(r31)', 'rlwinm. r10,r10,0,26,26', 'beq 0x1', 'lbz r10,100(r31)', 'rlwinm. r10,r10,0,25,25']
        got = values({'a': bind(), 'b': bind(), 'rect': rect, 'kick': kick(2), 'close': close(0x20)})
        self.assertEqual([got[f] for f in ('tiling_options_mask', 'tiling_whole_mask', 'recording_mask',
                                           'direct_scratch_mask', 'no_segment_mask')], [0x20, 0x40, 0x80, 2, 0x20])
        self.assertNotIn('direct_scratch_mask', values({'kick': kick(2)[:-2], 'close': close(0x20)}))  # tested, never set

    def test_query_byte(self):
        """The query byte's place from the close and the kick, wherever it is; the bits only in that byte."""
        fields = ('query_flags', 'no_segment_mask', 'direct_scratch_mask')
        for order in ('start first', 'cursor first', 'test last'):
            for byte in (101, 777):
                got = values({'kick': kick(4, byte), 'close': close(0x80, byte, order=order)})
                self.assertEqual([got.get(f) for f in fields], [byte, 0x80, 4], order)
        no_start = {f: v for f, v in AT.items() if f != 'segment_start'}
        self.assertEqual(values({'kick': kick(2), 'close': close(0x20)}, no_start)['no_segment_mask'], 0x20)
        self.assertEqual(values({}, AT, {'kick': kick(2), 'close': close(0x20)})['query_flags'], 101)
        self.assertEqual(values({'kick': kick(2)}, {**AT, 'query_flags': 101}).get('direct_scratch_mask'), 2)

    def test_query_byte_unread(self):
        for bodies in ({'kick': kick(2, 101), 'close': close(0x20, 102)},             # two bytes
                       {'close': close(0x20)}, {'kick': kick(2)},                     # one reading
                       {'kick': kick(2), 'close': close(0x20, start=600)},            # not the layout's segment
                       {'kick': kick(2), 'close': close(0x20)[:-2]},                  # the segment not opened again
                       {'kick': kick(2), 'close': ['lbz r11,101(r31)', 'bl 0x9'] + close(0x20)[1:]}):  # a call between
            self.assertNotIn('query_flags', values(bodies), bodies)
            self.assertNotIn('no_segment_mask', values(bodies), bodies)
        two = values({'kick': kick(2), 'a': close(0x20), 'b': close(0x40)})
        self.assertEqual((two.get('query_flags'), 'no_segment_mask' in two), (101, False))

    def test_titles(self):
        ran = 0
        every = sorted(p.parent.name for p in (ROOT / 'titles').glob('*/d3d_layout.json'))
        for title in ['crackdown'] + (every if ALL else ['tdu', 'sonic06', 'burnoutparadise']):
            config = next(p for p in (ROOT / 'titles' / title / f for f in ('pipeline.json', 'progress.json')) if p.exists())
            pipeline = json.loads(config.read_text(encoding='utf-8'))
            folders = pipeline.get('generated') or []
            folders = [folders] if isinstance(folders, str) else folders
            if not folders or not all(Path(f).exists() for f in folders):
                continue
            ran += 1
            path = ROOT / 'titles' / title / 'd3d_layout.json'
            fields = ({f: d['value'] for f, d in json.loads(path.read_text(encoding='utf-8'))['fields'].items()}
                      if path.exists() else lm.layout_defaults())
            bodies = lm.raw_bodies(title)
            got = values({n: a for n, a in bodies.items() if lm.in_ranges(n, lm.d3d_range(title))}, fields, bodies)
            for field, value in got.items():
                self.assertEqual(fields.get(field), value, f'{title} {field}')
            if title == 'crackdown':
                self.assertEqual(set(got), {'query_flags', *fb.FIELDS})
        print(f'{ran} titles read')


if __name__ == '__main__':
    ALL = '--all' in sys.argv
    unittest.main(argv=[a for a in sys.argv if a != '--all'])
