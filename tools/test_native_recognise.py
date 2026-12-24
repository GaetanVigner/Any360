#!/usr/bin/env python3
"""tools/native_recognise.py's reading of recompiled bodies on made-up functions: branch targets inside a function as
offsets, calls as EXT with their callees listed; the address halves lis / addi build and the stack offsets are not
differences; a device field that both layouts name is a moved field, one they do not name or a state number is a
difference (sibling setters that differ only by those are never the same function); handler expressions of the ports'
binding macros in ANY360_XDK_BIND's form. The state a D3D setter marks dirty, by its runtime's groups: SetIndices and
SetRenderState_PrimitiveResetIndex of three runtimes (Crackdown, Sonic 06, Test Drive Unlimited) told apart, and an
anchor named as the other one left out.

    python tools/test_native_recognise.py
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import d3d_dirty  # noqa: E402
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
        self.assertEqual(nr.cut(['li r3,0', 'blr', 'nop', 'nop']), ['li r3,0', 'blr'])


class Differences(unittest.TestCase):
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


# The two setters in three runtimes, and where each keeps the groups they mark (d3d_dirty.GROUPS).
NEW = d3d_dirty.REFERENCE
OLD = dict(NEW, wrap=(16, 48), shader=(16, 52), vgt=(24, 22), surface=(24, 38), stage=(16, 43), raster=(24, 59))
CRACKDOWN_INDICES = ['stw r4,11540(r3)', 'ld r11,16(r3)', 'oris r11,r11,8', 'std r11,16(r3)', 'blr']
CRACKDOWN_RESET = ['li r12,1', 'stw r4,10328(r3)', 'ld r11,16(r3)', 'rldicr r12,r12,38,63', 'or r11,r11,r12',
                   'std r11,16(r3)', 'blr']
OLD_RESET = ['stw r4,10328(r3)', 'ld r11,24(r3)', 'oris r11,r11,8', 'std r11,24(r3)', 'blr']  # 825429F0, 82666F70
SONIC06_INDICES = ['li r12,1', 'stw r4,11536(r3)', 'ld r11,16(r3)', 'rldicr r12,r12,51,63', 'or r11,r11,r12',
                   'std r11,16(r3)', 'blr']                                                    # 825470F8
TDU_INDICES = [x.replace('11536', '11544') for x in SONIC06_INDICES]                           # 8266C1F0


class Dirty(unittest.TestCase):
    def test_marks_by_group(self):
        indices, reset = {('shader', 4)}, {('vgt', 1 << 17)}
        self.assertEqual(nr.dirty(CRACKDOWN_INDICES, NEW)[0], indices)
        self.assertEqual(nr.dirty(SONIC06_INDICES, OLD)[0], indices)
        self.assertEqual(nr.dirty(TDU_INDICES, OLD)[0], indices)
        self.assertEqual(nr.dirty(CRACKDOWN_RESET, NEW)[0], reset)
        self.assertEqual(nr.dirty(OLD_RESET, OLD)[0], reset)

    def test_same_shape_other_function(self):
        self.assertEqual(nr.masked(CRACKDOWN_INDICES), nr.masked(OLD_RESET))
        self.assertEqual(nr.masked(CRACKDOWN_RESET), nr.masked(SONIC06_INDICES))
        for a, b in ((CRACKDOWN_INDICES, OLD_RESET), (CRACKDOWN_RESET, SONIC06_INDICES)):
            self.assertFalse(nr.same_dirty(nr.dirty(a, NEW), nr.dirty(b, OLD), NEW, OLD))
        self.assertTrue(nr.same_dirty(nr.dirty(CRACKDOWN_INDICES, NEW), nr.dirty(TDU_INDICES, OLD), NEW, OLD))

    def test_group_not_read(self):
        partial = {g: p for g, p in OLD.items() if g != 'vgt'}
        unread = nr.dirty(OLD_RESET, partial)
        self.assertIsNone(unread[0])
        self.assertTrue(nr.same_dirty(unread, unread, partial, partial))
        self.assertFalse(nr.same_dirty(unread, unread, partial, dict(partial, wrap=(16, 16))))
        self.assertFalse(nr.same_dirty(unread, nr.dirty(CRACKDOWN_RESET, NEW), partial, NEW))

    def test_misnamed_anchor(self):
        named = {('crackdown', 1): CRACKDOWN_INDICES, ('forza2', 2): CRACKDOWN_INDICES, ('sonic06', 3): SONIC06_INDICES,
                 ('tdu', 0x82666F70): OLD_RESET}
        placed = {'crackdown': NEW, 'forza2': NEW, 'sonic06': OLD, 'tdu': OLD}
        readings = {k: nr.dirty(b, placed[k[0]])[0] for k, b in named.items()}
        self.assertEqual(nr.anchor_conflicts(readings), ({('tdu', 0x82666F70)}, set()))
        readings[('tdu', 0x82666F70)] = nr.dirty(TDU_INDICES, OLD)[0]
        self.assertEqual(nr.anchor_conflicts(readings), (set(), set()))
        a, b = frozenset({('shader', 4)}), frozenset({('vgt', 1)})
        self.assertEqual(nr.anchor_conflicts({1: a, 2: b, 3: None, 4: frozenset(), 5: frozenset({('arguments', None)})}),
                         ({1, 2}, set()))

    def test_other_build(self):
        a, b = frozenset({('depth', 8), ('filter', 2)}), frozenset({('depth', 8)})
        self.assertEqual(nr.anchor_conflicts({1: a, 2: a, 3: b}), (set(), {3}))

    def test_marks_past_the_saves(self):
        saves = ['mflr r12', 'bl EXT', 'mr r31,r3', 'ld r11,16(r31)', 'oris r11,r11,8', 'std r11,16(r31)', 'blr']
        self.assertEqual(d3d_dirty.marks(saves), {16: 0x80000})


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
