#!/usr/bin/env python3
"""Tests of tools/d3d_title_rows.py: the candidates of a port's sources, what makes one certain, and the file as written.

    python tools/test_d3d_title_rows.py
"""
import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import d3d_title_rows as tr  # noqa: E402

ROWS = ('ROW("a", 826AF950, (xs::CullMode), (cs::StateInputs<1>), 1)\n'
        'ROW("b", 826AFE10, (xs::BlendField<any360::xdk::D3dBlendField::kColorSource>), (cs::X), 1)\n'
        'ROW("c", 826AD108, (xs::TextureLevelBytes), (cs::Y), 1)\n')


class TitleRows(unittest.TestCase):
    def test_candidates(self):
        source = ('// ANY360_XDK_BIND(82000000, D3dState<x::CullMode>)\n'
                  'ANY360_XDK_BIND(82000010, D3dState<::any360::host::rexglue::xdk::d3d_state::CullMode>)\n'
                  'ANY360_XDK_BIND(82000020, D3dState<::a::BlendField<::any360::xdk::D3dBlendField::kColorSource>>)  // note\n'
                  'ANY360_XDK_BIND(82000030, D3dState<::a::TextureLevelBytes32>)\n'
                  'ANY360_XDK_BIND(82000040, D3dState<::a::VertexBufferUnlock>)\n'
                  'ANY360_D3D_BIND(82000050, ResourceReleaseOrOriginal)\n'
                  'ANY360_XDK_BIND(82000060, D3dState<::a::Unknown>)\n'
                  'ANY360_XDK_BIND(82000070, CrtMemcpy)\n')
        self.assertEqual(tr.candidates([source], ROWS), (
            {'82000010': ['826AF950'], '82000020': ['826AFE10'], '82000030': ['826AD108']},
            {'82000040': ['826ACE90'], '82000050': ['826ACD08']}, {'82000060': 'Unknown'}))

    def test_certain(self):
        for verdict, evidence, expected in ((('same', '', []), '', 'same'), (('same', '', [400]), tr.SAME_CODE, None),
                                            (('undecided', 'bl', []), tr.SAME_CODE, 'copy'),
                                            (('undecided', 'bl', []), "97% the same as crackdown's", None),
                                            (('different', 'bytes', []), tr.SAME_CODE, None)):
            self.assertEqual(tr.certain('82000010', '826AF950', verdict, evidence), expected, (verdict, evidence))

    def test_write(self):
        """The committed file is the tool's own."""
        text = tr.FILE.read_text(encoding='utf-8')
        self.assertEqual(tr.write(json.loads(text)), text)

    def test_calls(self):
        """Every native of CALLS has its row."""
        rows = (tr.TESTS / 'd3d_call_rows.inc').read_text(encoding='utf-8')
        for native, address in tr.CALLS.items():
            self.assertIn(address, rows, native)


if __name__ == '__main__':
    unittest.main()
