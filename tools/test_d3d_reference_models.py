#!/usr/bin/env python3
"""Tests of tools/d3d_reference_models.py's rows with stand-ins (d3d_call_rows.inc): which rows a title has, which callees
are stood in for; and d3d_title_rows.json's "calls" against the rows and, where a title's generated code is on this
machine, against its functions.

    python tools/test_d3d_reference_models.py
"""
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_layout_map as lm  # noqa: E402
import d3d_reference_models as rm  # noqa: E402

TESTS = ROOT / 'layer/host/rexglue/tests'
ROWS = (TESTS / 'd3d_call_rows.inc').read_text(encoding='utf-8')
CALLS = json.loads((TESTS / 'd3d_title_rows.json').read_text(encoding='utf-8'))['calls']


class CallRows(unittest.TestCase):
    def test_rows(self):
        text = 'CALL_ROW("A", 82000000, (X<1, 2>), STOPS)\nCALL_ROW("B", 82000000, (Y), STOPS)\n// CALL_ROW("C", 1)\n'
        self.assertEqual(rm.call_rows('crackdown', text, {}), text.splitlines()[:2])
        self.assertEqual(rm.call_rows('tdu', text, {'83000000': '82000000'}),
                         ['CALL_ROW("A (TDU)", 83000000, (X<1, 2>), STOPS)', 'CALL_ROW("B (TDU)", 83000000, (Y), STOPS)'])
        self.assertEqual(rm.call_rows('tdu', text, {}), [])
        self.assertEqual(sum(line.startswith('CALL_ROW(') for line in ROWS.splitlines()),
                         len(rm.call_rows('crackdown', ROWS, {})))

    def test_stand_ins(self):
        """A callee that calls another function is stood in for; a leaf, its own loop and the function itself are not."""
        bodies = {'sub_82000000': ['bl 0x82000000', 'bl 0x82001000', 'bl 0x82002000', 'b 0x82003000'],
                  'sub_82001000': ['b 0x82001004', 'blr'], 'sub_82002000': ['bl 0x82001000', 'blr'],
                  'sub_82003000': ['b 0x82002000']}
        self.assertEqual(rm.stand_ins(bodies, ['82000000']), ['82002000', '82003000'])
        self.assertEqual(rm.stand_ins(bodies, ['82001000']), [])

    def test_titles(self):
        known = {m.group(3) for m in rm.CALL_ROW.finditer(ROWS)}
        for title, given in CALLS.items():
            self.assertLessEqual(set(given.values()), known, title)
            pipeline = json.loads(next(p for p in (ROOT / 'titles' / title / f for f in ('pipeline.json', 'progress.json'))
                                       if p.exists()).read_text(encoding='utf-8'))
            if not Path(rm.module(pipeline)).exists():
                continue
            bodies = {n[-8:].upper(): a for n, a in lm.raw_bodies(title).items()}
            for address, crackdown in given.items():
                asm = bodies[address]
                atomic = 'addi r10,r10,%d' % (1 if crackdown == '826ACC90' else -1)
                if crackdown in ('826ACC90', '826ACD08'):
                    self.assertIn(atomic, asm, '%s %s' % (title, address))


if __name__ == '__main__':
    unittest.main()
