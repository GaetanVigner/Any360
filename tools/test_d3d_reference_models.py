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
        self.assertEqual(sum(line.startswith('CALL_ROW(') and ', 0000000' not in line for line in ROWS.splitlines()),
                         len(rm.call_rows('crackdown', ROWS, {})))

    def test_draw_up(self):
        """DrawVerticesUP's row is found under any title's name; one the bench cannot run stops the tool."""
        import d3d_draw_up as up
        asked, read = [], up.read_form
        self.addCleanup(setattr, up, 'read_form', read)

        def gives(form):
            up.read_form = lambda generated, address: asked.append((generated, address)) or form
        plain, empty = up.Form('A', 'B', None, None, False), up.Form('A', 'B', 10808, 'C', True)
        rows = '\n'.join(rm.call_rows('sonic06', ROWS, {'826FE5C0': '826B9688'}))
        reference = '\n'.join(rm.call_rows('crackdown', ROWS, {}))
        gives(empty)
        rm.check_draw_up('sonic06', rows, 'folder')
        self.assertRaises(SystemExit, rm.check_draw_up, 'crackdown', reference, 'folder')
        self.assertEqual(asked, [('folder', '826FE5C0'), ('folder', '826B9688')])
        gives(plain)
        rm.check_draw_up('crackdown', reference, 'folder')
        for form in (None, empty._replace(empty=False)):
            gives(form)
            self.assertRaises(SystemExit, rm.check_draw_up, 'sonic06', rows, 'folder')
        rm.check_draw_up('sonic06', 'CALL_ROW("A", 82000000, (Unlock), WHOLE)', 'folder')

    def test_level_forms(self):
        """A D3D_TextureLevelBytes row takes the native of its function's form; a function of no form stops the tool."""
        import d3d_level_bytes as lb
        self.addCleanup(setattr, lb, 'found_in', lb.found_in)
        lb.found_in = lambda generated: [(0x82000000, [], '', 'kByKind'), (0x82001000, [], '', 'kAlways32'),
                                         (0x82002000, [], '', None)]
        row = 'ROW("Texture level bytes", %s, (xs::TextureLevelBytes%s), (cs::TextureLevelInputs))\n'
        for address, form in (('82000000', ''), ('82001000', '32')):
            self.assertEqual(rm.level_forms('tdu', row % (address, ''), 'folder'), row % (address, form))
        for address in ('82002000', '82003000'):
            self.assertRaises(SystemExit, rm.level_forms, 'tdu', row % (address, ''), 'folder')
        self.assertEqual(rm.level_forms('crackdown', row % ('82002000', ''), 'folder'), row % ('82002000', ''))

    def test_stand_ins(self):
        """A callee that calls another function is stood in for; a leaf, its own loop and the function itself are not."""
        bodies = {'sub_82000000': ['bl 0x82000000', 'bl 0x82001000', 'bl 0x82002000', 'b 0x82003000'],
                  'sub_82001000': ['b 0x82001004', 'blr'], 'sub_82002000': ['bl 0x82001000', 'blr'],
                  'sub_82003000': ['b 0x82002000']}
        self.assertEqual(rm.stand_ins(bodies, ['82000000']), ['82002000', '82003000'])
        self.assertEqual(rm.stand_ins(bodies, ['82000000', '82002000']), ['82003000'])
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
