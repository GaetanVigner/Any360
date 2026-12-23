#!/usr/bin/env python3
"""tools/native_recognise.py's reading of recompiled bodies on made-up functions: branch targets inside a function as
offsets, calls as EXT with their callees listed; the address halves lis / addi build and the stack offsets are not
differences; a device field that both layouts name is a moved field, one they do not name or a state number is a
difference (sibling setters that differ only by those are never the same function); handler expressions of the ports'
binding macros in ANY360_XDK_BIND's form. Of --candidates: renamed registers and absolute addresses are no difference,
a sibling's constant, a moved field and another branch target are; the closest function first, its callees compared.

    python tools/test_native_recognise.py
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_recognise as nr  # noqa: E402


def body(start, lines):
    return nr.normalize(start, lines)[0]


class Normalize(unittest.TestCase):
    def test_branches(self):
        b, callees = nr.normalize(0x82000000, ['cmplwi cr6,r4,0', 'bne cr6,0x82000008', 'bl 0x82100000',
                                               'b 0x82200000', 'blr'])
        self.assertEqual(b[1], 'bne cr6,@8')
        self.assertEqual(b[2], 'bl EXT')
        self.assertEqual(callees, (0x82100000, 0x82200000))

    def test_same_code_elsewhere(self):
        a = body(0x82000000, ['lwz r11,0(r3)', 'beq cr6,0x82000008', 'blr'])
        b = body(0x83000000, ['lwz r11,0(r3)', 'beq cr6,0x83000008', 'blr'])
        self.assertEqual(a, b)

    def test_cut_after_last_return(self):
        self.assertEqual(nr.cut(0x82000000, ['li r3,0', 'blr', 'nop', 'nop']), ['li r3,0', 'blr'])


class Differences(unittest.TestCase):
    def test_cut_at_the_functions_own_end(self):
        own = ['cmpwi cr6,r3,0', 'beq cr6,0x82000010', 'li r3,1', 'blr', 'li r3,0', 'blr']
        glued = ['li r11,-32', 'lvx128 v126,r11,r12', 'li r11,-16', 'lvx128 v127,r11,r12', 'blr']
        self.assertEqual(nr.cut(0x82000000, own + glued), own)
        self.assertEqual(nr.cut(0x82000000, own), own)
        # A patched function's comments between its instructions stay, and do not shift the branch targets.
        patched = own[:2] + ['Patched by the title'] + own[2:]
        self.assertEqual(nr.cut(0x82000000, patched + glued), patched)

    def test_addresses_and_stack(self):
        a = ['lis r11,-32000', 'addi r11,r11,100', 'lwz r10,4(r11)', 'stw r10,80(r1)', 'blr']
        b = ['lis r11,-31990', 'addi r11,r11,260', 'lwz r10,12(r11)', 'stw r10,96(r1)', 'blr']
        kinds = {k for k, *_ in nr.differences(a, b)}
        self.assertEqual(kinds, {'address', 'stack'})

    def test_moved_field(self):
        a = ['lwz r11,10420(r3)', 'rlwinm r3,r11,24,29,31', 'blr']
        b = ['lwz r11,10548(r3)', 'rlwinm r3,r11,24,29,31', 'blr']
        diffs = nr.differences(a, b)
        self.assertEqual([(k, x, y) for k, x, y, _ in diffs], [('field', 10420, 10548)])
        self.assertEqual(nr.explained(diffs, {'depth_control': 10420}, {'depth_control': 10548}), ['depth_control'])
        self.assertIsNone(nr.explained(diffs, {'depth_control': 10420}, {'depth_control': 10552}))
        self.assertIsNone(nr.explained(diffs, {}, {}))

    def test_sibling_setter(self):
        a = ['lwz r11,10420(r3)', 'rlwimi r11,r4,8,21,23', 'stw r11,10420(r3)', 'blr']
        b = ['lwz r11,10548(r3)', 'rlwimi r11,r4,11,18,20', 'stw r11,10548(r3)', 'blr']
        self.assertEqual(nr.masked(a), nr.masked(b))
        diffs = nr.differences(a, b)
        self.assertIn('value', {k for k, *_ in diffs})
        self.assertIsNone(nr.explained(diffs, {'depth_control': 10420}, {'depth_control': 10548}))


class Candidates(unittest.TestCase):
    A, B = 0x82000000, 0x83000000

    def diffs(self, a, b, *layouts):
        return [d[:3] for d in nr.operand_differences(body(self.A, a), body(self.B, b), *layouts)]

    def test_registers_renamed(self):
        a = ['lwz r11,4(r3)', 'addi r11,r11,1', 'stw r11,80(r1)', 'blr']
        self.assertEqual(self.diffs(a, ['lwz r10,4(r3)', 'addi r10,r10,1', 'stw r10,80(r1)', 'blr']), [])
        self.assertEqual(self.diffs(a, ['lwz r10,4(r3)', 'addi r10,r9,1', 'stw r10,80(r1)', 'blr']),
                         [('register', 'register', '')])
        self.assertEqual(self.diffs(['mr r3,r1', 'blr'], ['mr r3,r4', 'blr']), [('register', 'register', '')])

    def test_two_digit_numbers(self):
        self.assertEqual(self.diffs(['li r15,25', 'blr'], ['li r16,26', 'blr']), [('25', '26', '')])

    def test_addresses(self):
        a = ['lis r11,-32000', 'addi r11,r11,100', 'lis r10,-32000', 'lwz r9,8(r10)', 'blr']
        b = ['lis r11,-31990', 'addi r11,r11,260', 'lis r10,-31980', 'lwz r9,-12(r10)', 'blr']
        self.assertEqual(self.diffs(a, b), [])
        self.assertEqual(self.diffs(['lis r11,3', 'ori r11,r11,17405', 'blr'], ['lis r11,3', 'ori r11,r11,17406', 'blr']),
                         [('17405', '17406', '')])
        self.assertEqual(self.diffs(['lis r11,-32000', 'li r11,5', 'lwz r9,8(r11)'],
                                    ['lis r11,-32000', 'li r11,5', 'lwz r9,12(r11)']), [('8', '12', '')])

    def test_fields_and_siblings(self):
        a = ['lwz r11,10420(r3)', 'rlwimi r11,r4,8,21,23', 'blr']
        b = ['lwz r11,10548(r3)', 'rlwimi r11,r4,11,21,23', 'blr']
        self.assertEqual(self.diffs(a, b, {'depth_control': 10420}, {'depth_control': 10548}),
                         [('10420', '10548', 'depth_control'), ('8', '11', '')])

    def test_branch_targets(self):
        a = ['cmpwi r3,0', 'beq 0x8200000c', 'li r3,1', 'blr']
        self.assertEqual(self.diffs(a, ['cmpwi r3,0', 'beq 0x8300000c', 'li r3,1', 'blr']), [])
        self.assertEqual(self.diffs(a, ['cmpwi r3,0', 'beq 0x83000008', 'li r3,1', 'blr']), [('12', '8', '')])

    def test_patched_body(self):
        self.assertEqual(nr.instructions(('li r3,0', 'HAND PATCH', 'blr')), ('li r3,0', 'blr'))

    def test_list(self):
        want = {0x82000000: 'atof', 0x82000010: 'rand'}
        self.assertEqual(nr.read_candidates('0x82000000=atof,82000010=rand'), want)
        self.assertEqual(nr.read_candidates('address\tname\n82000000\tatof\tx\n0x82000010\trand\n'), want)

    def test_ranking(self):
        def bodies(start, functions):
            return {start + a: nr.normalize(start + a, lines) for a, lines in functions.items()}
        wrapper = 'b 0x%08x'
        title = bodies(self.A, {0: ['li r4,0', wrapper % (self.A + 0x100)], 0x100: ['li r3,7', 'blr'],
                                0x200: ['li r3,1', 'nop', 'nop']})
        other = bodies(self.B, {0: ['li r4,64', wrapper % (self.B + 0x100)], 0x20: ['li r4,0', wrapper % (self.B + 0x100)],
                                0x40: ['li r4,0', wrapper % 0x83900000], 0x100: ['li r3,8', 'blr']})
        names = {self.B: 'fopen', self.B + 0x40: 'atof', self.B + 0x100: '_atof_l'}
        found = nr.compare_candidates({self.A: 'atof', self.A + 0x200: 'none', 0x82000300: 'nowhere'}, title, {},
                                      [('other', other, {self.B: 3}, names, {})])
        rows = found[self.A]
        self.assertEqual([(r['name'], len(r['differences'])) for r in rows], [('atof', 0), ('', 0), ('fopen', 1)])
        self.assertEqual(rows[0]['callees'][0]['state'], 'import or none')
        self.assertEqual((rows[1]['callees'][0]['name'], rows[1]['callees'][0]['state']), ('_atof_l', '1 operand differs'))
        self.assertEqual(rows[2]['call_sites'], 3)
        self.assertEqual((found[self.A + 0x200], found[0x82000300]), ([], []))


class Handlers(unittest.TestCase):
    def test_forms(self):
        x = '::any360::host::rexglue::xdk::d3d_state::'
        self.assertEqual(nr.handler_of('CRACKDOWN_BIND_ANY360', 'D3dState<d3d_state::ZEnable>'),
                         ('D3dState<' + x + 'ZEnable>', 'xdk'))
        self.assertEqual(nr.handler_of('CODBO_BIND_UNCHECKED', 'xn::D3dState<xs::ViewportEnable>'),
                         ('D3dState<' + x + 'ViewportEnable>', 'xdk'))
        self.assertEqual(nr.handler_of('CODBO_BIND_UNCHECKED', 'dd::LinkShadersOrOriginal'),
                         ('LinkShadersOrOriginal', 'd3d_draw'))
        self.assertEqual(nr.handler_of('CRACKDOWN_BIND_D3D', 'ClearOrOriginal'), ('ClearOrOriginal', 'd3d_draw'))
        self.assertEqual(nr.handler_of('ANY360_XDK_BIND', 'CrtMemcpy'), ('CrtMemcpy', 'xdk'))
        self.assertEqual(nr.split_args('82B90FC0, D3dState<A<1, 2>>, &k'), ['82B90FC0', ' D3dState<A<1, 2>>', ' &k'])


if __name__ == '__main__':
    unittest.main()
