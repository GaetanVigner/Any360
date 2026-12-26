#!/usr/bin/env python3
"""The pair of the device a title's runtime takes room through (tools/d3d_allocator.py): on functions written here, in the
title's header, and on Test Drive Unlimited's and Crackdown's generated code when it is on this machine.

    python tools/test_d3d_allocator.py
"""
import json
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_allocator as da  # noqa: E402
import d3d_layout_header as lh  # noqa: E402
import test_d3d_draw_up as draws  # noqa: E402

BEGIN, ROOM = ['mflr r12', 'bl 0x82000700', 'blr'], 0x82000700
CALL = ['lwz r3,13168(r31)', 'addi r5,r1,80', 'lwz r11,13164(r31)', 'li r4,1', 'mtctr r11', 'bctrl', 'blr']
SEGMENT = ['lwz r9,13160(r3)', 'lwz r10,156(r9)', 'lwz r9,152(r9)', 'blr']
RING = ['mflr r12', 'lwz r10,156(r9)', 'lwz r9,152(r9)', 'bl 0x82000900', 'blr']


def store(address):
    """A function that puts a code address in the pair, as the runtime's: the address formed around another store."""
    high, low = (address + 0x8000) >> 16, (address & 0xFFFF) - (0x10000 if address & 0x8000 else 0)
    return ['lis r11,%d' % (high - 0x10000), 'stw r31,13168(r31)', 'addi r11,r11,%d' % low, 'b 0x82000990',
            'lwz r11,168(r30)', 'stw r11,13164(r31)', 'blr']


class Allocator(unittest.TestCase):
    def read(self, functions):
        with tempfile.TemporaryDirectory() as folder:
            whole = {0x82001000: draws.plain(0x82001000), 0x82000100: BEGIN, 0x82000200: ['blr'], **functions}
            pathlib.Path(folder, 'title_recomp.0.cpp').write_text(
                ''.join(draws.function(a, b) for a, b in whole.items()), encoding='utf-8')
            return da.allocator(folder), lh.title_header('none', generated=folder)

    def test_pair(self):
        whole = {ROOM: CALL, 0x82008800: SEGMENT, 0x82000800: RING, 0x82000A00: store(0x82008800),
                 0x82000B00: store(0x82000800)}
        got, header = self.read(whole)
        self.assertEqual(got, da.Allocator(13164, '82008800'))
        self.assertIn('l.allocator = {13164u, 0x82008800u};', header)
        for change in ({0x82000A00: ['blr']}, {0x82008800: RING}, {0x82000B00: store(0x82000C00), 0x82000C00: SEGMENT}):
            got, header = self.read({**whole, **change})  # its function not stored, another's, or two
            self.assertEqual(got, da.Allocator(13164, None))
            self.assertIn('l.allocator = {13164u, 0x0u};', header)

    def test_none(self):
        for room in (['lwz r11,152(r30)', 'blr'], [i.replace('r4,1', 'r4,2') for i in CALL],
                     [i.replace('13168', '13172') for i in CALL]):
            got, header = self.read({ROOM: room, 0x82008800: SEGMENT, 0x82000A00: store(0x82008800)})
            self.assertIsNone(got)
            self.assertNotIn('l.allocator', header)

    def test_titles(self):
        for title, want in (('tdu', da.Allocator(13164, '82681958')), ('crackdown', None)):
            folder = json.loads((ROOT / 'titles' / title / 'pipeline.json').read_text(encoding='utf-8')).get('generated')
            folder = folder[0] if isinstance(folder, list) else folder
            if folder and pathlib.Path(folder).exists():
                self.assertEqual(da.allocator(folder), want, title)


if __name__ == '__main__':
    unittest.main()
