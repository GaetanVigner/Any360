#!/usr/bin/env python3
"""tools/vector_alias_check.py: a lane read after another lane of the same register was written is found, the
statements the fixed builders emit and the lane-wise forms that only read their own lane are not; then every title on
this machine against tools/vector_alias_pending.json."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import vector_alias_check  # noqa: E402


def stock_vpkuhus(d, a, b):
    lines = []
    for i in range(8):
        lines.append(f'\tctx.v{d}.u8[{15 - i}] = ctx.v{a}.u16[{7 - i}] > 0xFF ? 0xFF : (uint8_t)ctx.v{a}.u16[{7 - i}];')
        lines.append(f'\tctx.v{d}.u8[{7 - i}] = ctx.v{b}.u16[{7 - i}] > 0xFF ? 0xFF : (uint8_t)ctx.v{b}.u16[{7 - i}];')
    return lines


def stock_vpkuwus(d, a, b):
    lines = []
    for i in range(4):
        lines.append(f'\tctx.v{d}.u16[{7 - i}] = ctx.v{a}.u32[{3 - i}] > 0xFFFF ? 0xFFFF : (uint16_t)ctx.v{a}.u32[{3 - i}];')
        lines.append(f'\tctx.v{d}.u16[{3 - i}] = ctx.v{b}.u32[{3 - i}] > 0xFFFF ? 0xFFFF : (uint16_t)ctx.v{b}.u32[{3 - i}];')
    return lines


def source(*instructions):
    text = 'DEFINE_REX_FUNC(sub_82000000) {\n\tREX_FUNC_PROLOGUE();\n'
    for comment, lines in instructions:
        text += f'\t// {comment}\n' + '\n'.join(lines) + '\n'
    return text + '\t// blr\n\treturn;\n}\n'


def found(*instructions):
    sites = []
    vector_alias_check.scan_text(source(*instructions), sites)
    return sites


class Statements(unittest.TestCase):
    def test_stock_pack_into_a_source(self):
        self.assertEqual(found(('vpkuhus v0,v0,v11', stock_vpkuhus(0, 0, 11))),
                         [('sub_82000000', 'vpkuhus', 'v0,v0,v11')])
        self.assertEqual(len(found(('vpkuhus v0,v13,v0', stock_vpkuhus(0, 13, 0)))), 1)
        self.assertEqual(len(found(('vpkuwus v0,v0,v12', stock_vpkuwus(0, 0, 12)),
                                   ('vpkuwus v11,v10,v11', stock_vpkuwus(11, 10, 11)))), 2)

    def test_stock_pack_into_another_register(self):
        self.assertEqual(found(('vpkuhus v1,v2,v3', stock_vpkuhus(1, 2, 3)),
                               ('vpkuwus v4,v5,v6', stock_vpkuwus(4, 5, 6))), [])

    def test_fixed_pack(self):
        fixed = ['\tsimde_mm_store_si128((simde__m128i*)ctx.v0.u8, simde_mm_packus_epi16(simde_mm_min_epu16('
                 'simde_mm_load_si128((simde__m128i*)ctx.v11.u16), simde_mm_set1_epi16(0xFF)), simde_mm_min_epu16('
                 'simde_mm_load_si128((simde__m128i*)ctx.v0.u16), simde_mm_set1_epi16(0xFF))));']
        self.assertEqual(found(('vpkuhus v0,v0,v11', fixed)), [])

    def test_own_lane_read_back(self):
        half = ['\tctx.v0.u16[7] = ctx.v0.u32[3] > 0 ? 1 : 0;', '\tctx.v0.u16[7] |= ((ctx.v1.u32[3]&0x80000000)>>16);']
        self.assertEqual(found(('vpkd3d128 v0,v1,5,2,2', half)), [])

    def test_same_lane_in_place(self):
        shifts = [f'\tctx.v6.s32[{i}] = ctx.v6.s32[{i}] >> (ctx.v6.u8[{4 * i}] & 0x1F);' for i in range(4)]
        self.assertEqual(found(('vsraw v6,v6,v6', shifts)), [])

    def test_in_place_half_pack(self):
        lanes = []
        for i in range(4):
            lanes.append(f'\tctx.v0.u16[{7 - i}] = uint16_t(ctx.v0.u32[{3 - i}] >> 13);')
            lanes.append(f'\tctx.v0.u16[{7 - i}] |= ((ctx.v0.u32[{3 - i}]&0x80000000)>>16);')
        self.assertEqual(len(found(('vpkd3d128 v0,v0,5,2,2', lanes))), 1)

    def test_function_names(self):
        text = source(('vpkuhus v1,v2,v3', stock_vpkuhus(1, 2, 3)))
        text += source(('vpkuhus v4,v4,v5', stock_vpkuhus(4, 4, 5))).replace('sub_82000000', 'sub_82000040')
        sites = []
        vector_alias_check.scan_text(text, sites)
        self.assertEqual(sites, [('sub_82000040', 'vpkuhus', 'v4,v4,v5')])


class Pending(unittest.TestCase):
    def test_more_sites_than_pending_fail(self):
        self.assertTrue(vector_alias_check.compare('t', {'vpkuwus': 5}, {'vpkuwus': 4})[0])
        self.assertTrue(vector_alias_check.compare('t', {'vpkd3d128': 1}, {})[0])

    def test_fewer_sites_than_pending_pass_and_ask_to_lower(self):
        failed, line = vector_alias_check.compare('t', {}, {'vpkuwus': 4})
        self.assertFalse(failed)
        self.assertIn('lower its entry', line)

    def test_same_sites_pass(self):
        self.assertEqual(vector_alias_check.compare('t', {'vpkuwus': 4}, {'vpkuwus': 4}),
                         (False, "vector_alias_check: t: {'vpkuwus': 4} (as expected)"))


class Titles(unittest.TestCase):
    def test_titles_against_pending(self):
        self.assertFalse(vector_alias_check.check_titles())


if __name__ == '__main__':
    unittest.main()
