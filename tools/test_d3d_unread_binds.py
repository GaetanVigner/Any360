#!/usr/bin/env python3
"""Tests of tools/d3d_unread_binds.py (what a native needs, read from Any360's sources; a port's bindings on a field its
layout leaves unread) and of the RingAlloc reading of tools/d3d_layout_map.py.

    python tools/test_d3d_unread_binds.py
"""
import contextlib
import io
import json
import re
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_layout_header  # noqa: E402
import d3d_layout_map as lm  # noqa: E402
import d3d_unread_binds as ub  # noqa: E402

TESTS = ROOT / 'layer/host/rexglue/tests'
SOURCES = ub.Sources()
RING = ('mflr r12 ; bl 0x826de8cc ; stwu r1,-112(r1) ; mr r31,r3 ; mr r29,r4 ; rlwinm r30,r29,2,0,29 ; lwz r11,40(r31) ; '
        'lwz r10,44(r31) ; add r11,r30,r11 ; cmplw cr6,r11,r10 ; ble cr6,0x8253e2bc ; bl 0x8253e060 ; lwz r11,40(r31) ; '
        'lwz r10,44(r31) ; add r11,r30,r11 ; cmplw cr6,r11,r10 ; ble cr6,0x8253e2bc ; mr r4,r29 ; mr r3,r31 ; '
        'bl 0x8253dd20 ; cmplwi r3,0 ; li r3,0 ; beq 0x8253e2c0 ; lwz r3,40(r31) ; addi r1,r1,112 ; b 0x826de91c')

RING_MIXED = ('mflr r12 ; bl 0x8360dadc ; stwu r1,-112(r1) ; lwz r11,48(r3) ; rlwinm r30,r4,2,0,29 ; lwz r10,52(r3) ; '
              'mr r31,r3 ; add r11,r30,r11 ; mr r29,r4 ; cmplw cr6,r11,r10 ; ble cr6,0x8365cf3c ; bl 0x8365cc90 ; '
              'lwz r11,48(r31) ; lwz r10,52(r31) ; add r11,r30,r11 ; cmplw cr6,r11,r10 ; ble cr6,0x8365cf3c ; mr r4,r29 ; '
              'mr r3,r31 ; bl 0x8365bb68 ; cmplwi r3,0 ; bne 0x8365cf3c ; lwz r11,48(r31) ; lwz r10,52(r31) ; '
              'add r11,r30,r11 ; cmplw cr6,r11,r10 ; bgt cr6,0x8365cf40 ; lwz r3,48(r31) ; addi r1,r1,112 ; b 0x8360db2c')


class Needs(unittest.TestCase):
    def test_real(self):
        """Natives of each way of asking: DeviceField, a function called, SetterNeeds, LayoutHas, a field descriptor."""
        def has(native, *fields):
            self.assertLessEqual(set(fields), SOURCES.needs(native, True), native)
        has('Reserve', 'command_cursor', 'command_limit')
        has('GpuBeginShaderConstantF4', 'command_cursor', 'command_limit', 'float_constant_base[0]', 'float_dirty[*]')
        has('BeginVizQuery', 'command_cursor', 'command_end', 'viz_ids', 'viz_depth', 'viz_used', 'viz_control')
        has('QueryGetData', 'query_frame', 'query_blocks', 'gpu_done_frame', 'query_flags')
        has('CullMode', 'mode_control', 'dirty_word[0]')
        has('IntConstants', 'int_constants[*]', 'dirty_word[10]')
        has('SetTexture', 'fetch_constants', 'texture_bound', 'dirty_word[5]')
        self.assertNotIn('command_limit', SOURCES.needs('QueryGetData', True))
        self.assertEqual(SOURCES.needs('FormatBlock', True), set())
        self.assertIn('stencil_ref_mask', SOURCES.of_text('Field<any360::xdk::d3d_fields::kStencilRef>', True))
        self.assertIn('wrapping', SOURCES.of_text('Field<any360::xdk::d3d_fields::kWrap9>', True))
        self.assertIn('fetch_constants', SOURCES.of_text('Field<any360::xdk::d3d_fields::kAddressU>', True))
        self.assertEqual(SOURCES.of_text('Field<any360::xdk::d3d_fields::kGetAddressU>', True), {'fetch_constants'})
        raster = SOURCES.constants['kD3dRasterGroup']
        has('BeginVizQuery', f'dirty_word[{raster}]', f'dirty_top[{raster}]')

    def test_every_row(self):
        """Every kind the limit bench binds is found in the sources."""
        for m in re.finditer(r'^ROW\("[^"]*", \w{8}, \((xs::(\w+).*?)\), \(cs', (TESTS / 'd3d_limit_rows.inc').read_text(
                encoding='utf-8'), re.M):
            self.assertIn(m.group(2), SOURCES.host, m.group(1))

    def test_masks(self):
        """A native that reaches a helper that marks a mask's groups has the groups named; only a read names none."""
        kinds = re.findall(r'^ROW\("[^"]*", \w{8}, \((xs::.*?)\), \(cs', (TESTS / 'd3d_limit_rows.inc').read_text(
            encoding='utf-8'), re.M)
        def unnamed(text):
            raw = SOURCES.raw(text, True)
            return bool(raw & ub.MASKED) and not any(re.match(r'dirty_word\[\d', f) for f in raw)
        getters = {k for k in kinds if 'd3d_fields::kGet' in k}
        self.assertGreater(len(getters), 30)
        self.assertEqual({k for k in kinds if unnamed(k)} - getters, set())
        for k in getters:
            self.assertFalse([f for f in SOURCES.of_text(k, True) if f.startswith('dirty_')], k)
        # Bound with an argument only, which has the mask.
        self.assertEqual({n for n in SOURCES.host if unnamed(f'xs::{n}')}, {'Field'})

    def test_mask(self):
        """The groups a native marks are its own: an unread one is reported for the native that marks it alone."""
        unread = {'dirty_word[10]', 'dirty_top[10]'}
        self.assertEqual(ub.missing(SOURCES.needs('CullMode', True), unread), set())
        self.assertEqual(ub.missing(SOURCES.needs('IntConstants', True), unread), unread)
        own = ub.Sources(['bool Read(const D3dLayout& l) { return l.dirty_word[G] != kD3dUnread; }\n'
                          'bool Mark() { return Read<D3dDirty{.state = uint64_t(1) << 55 | 0x100}>(l); }'], [])
        self.assertEqual(own.needs('Mark', False), {f'dirty_{f}[{g}]' for f in ('word', 'top') for g in (0, 4)})

    def test_guard(self):
        """A field asked for by another's value: Burnout Paradise's one pending byte, as its SetDepthStencilSurface tests."""
        needs, unread = SOURCES.needs('SetDepthStencilSurface', True), {'tiling_pending[0]'}
        self.assertIn('tiling_pending[0]?query_pending<2', needs)
        self.assertEqual(ub.missing(needs, unread, '', {'query_pending': 1}), set())
        self.assertEqual(ub.missing(needs, unread, '', {'query_pending': 2}), unread)
        self.assertEqual(ub.missing(needs, unread), unread)
        self.assertEqual(ub.missing(needs, {'tiling_pending[1]'}, '', {'query_pending': 1}), {'tiling_pending[1]'})
        self.assertEqual(ub.values_of(d3d_layout_header.title_header('burnoutparadise'))['query_pending'], 1)

    def test_missing(self):
        needs, unread = {'int_constants[*]', 'mode_control'}, {'int_constants[0]', 'color_control'}
        self.assertEqual(ub.missing(needs, unread, 'D3dState<xs::IntConstants<false>>'), {'int_constants[0]'})
        self.assertEqual(ub.missing(needs, unread, 'D3dState<xs::IntConstants<true>>'), set())
        self.assertEqual(ub.missing(needs, unread), {'int_constants[0]'})


class Bindings(unittest.TestCase):
    def check(self, source, header='  l.command_limit = 0xFFFFFFFFu;\n  l.command_cursor = 40u;\n'):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / 'natives.cpp').write_text(source, encoding='utf-8')
            names = ['natives.cpp']
            if header is not None:
                (folder / 'd3d_layout.h').write_text(header, encoding='utf-8')
                names.append('d3d_layout.h')
            (folder / 'list.txt').write_text('\n'.join(names), encoding='utf-8')
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                code = ub.write_check(['title9', str(folder / 'generated'), str(folder / 'list.txt'), str(folder),
                                       str(folder / 'stamp')])
            self.assertEqual((code, (folder / 'stamp').exists()), (0, True))
            return out.getvalue()

    def test_warning(self):
        out = self.check('\n// ANY360_XDK_BIND(82000000, D3dState<xs::Reserve>)\n'
                         'ANY360_XDK_BIND(8253E260, D3dState<xs::Reserve>)\n')
        self.assertIn('natives.cpp:3: warning: title9: sub_8253E260 is bound to D3dState<xs::Reserve>', out)
        self.assertIn('does not have command_limit', out)
        self.assertIn('title9: 1 D3D bindings', out)

    def test_value(self):
        out = self.check('ANY360_XDK_BIND_WITH(83667A38, D3dDirtyWords, title9_d3d::kLayout.command_cursor)\n',
                         '  l.command_cursor = 0xFFFFFFFFu;\n')
        self.assertIn('sub_83667A38', out)
        self.assertIn('does not have command_cursor', out)

    def test_quiet(self):
        for source, header in (('ANY360_XDK_BIND(82000000, D3dState<xs::Reserve>)\n', '  l.command_limit = 44u;\n'),
                               ('ANY360_XDK_BIND(82000000, D3dState<xs::Reserve>)\n', None),
                               ('ANY360_XDK_BIND(82000000, D3dState<xs::FormatBlock>)\n', '  l.command_limit = 0xFFFFFFFFu;\n'),
                               ('#define T_BIND(a, h) ANY360_XDK_BIND(a, h)\n', '  l.command_limit = 0xFFFFFFFFu;\n')):
            out = self.check(source, header)
            self.assertNotIn('warning', out)
            self.assertIn('title9: 0 D3D bindings', out)

    def test_descriptor(self):
        """A setter bound through a field descriptor needs the descriptor's member, for each of the descriptors."""
        names = [n for n in SOURCES.xdk if n.startswith('k') and any('D3dLayout::' in t for t in SOURCES.xdk[n])]
        self.assertGreater(len(names), 40)
        for name in names:
            for field in ub.MEMBER.findall(' '.join(SOURCES.xdk[name])):
                bind = 'X_BIND(83660408, D3dState<Field<any360::xdk::d3d_fields::%s>>)' % name
                self.assertEqual([f[4] for f in ub.check(SOURCES, [('a', bind)], {field})], [[field]], name)
                self.assertEqual(ub.check(SOURCES, [('a', bind)], {'viz_ids'}), [], name)

    def test_title_header(self):
        """The fields a generated header leaves unread are the ones its layout does not read."""
        for title in ('sonic06', 'tdu', 'nfsmw'):
            self.assertEqual(ub.unread_of(d3d_layout_header.title_header(title)),
                             set(d3d_layout_header.load(title)['unknown']), title)


class RingAlloc(unittest.TestCase):
    def test_read(self):
        asm = RING.split(' ; ')
        self.assertEqual(dict(lm.read_reserve({'sub_8253E260': asm, 'sub_82000000': ['blr'] * 20})), {(40, 44): {'sub_8253E260'}})
        for title, function in ((40, 44), RING), ((48, 52), RING_MIXED):
            self.assertEqual(dict(lm.read_reserve({'sub_1': function.split(' ; ')})), {title: {'sub_1'}})
        mixed = RING_MIXED.split(' ; ')
        self.assertEqual(lm.read_reserve({'sub_1': [i.replace('lwz r10,52(r3)', 'lwz r10,56(r3)') for i in mixed]}), {})
        self.assertEqual(lm.read_reserve({'sub_1': [i.replace('r4,2,0,29', 'r5,2,0,29') for i in mixed]}), {})
        self.assertEqual(lm.read_reserve({'sub_1': [i.replace('lwz r3,40(r31)', 'lwz r3,48(r31)') for i in asm]}), {})
        self.assertEqual(lm.read_reserve({'sub_1': [i.replace('mr r29,r4', 'mr r29,r5') for i in asm]}), {})

    def put(self, bodies):
        out = {'command_limit': {'value': 128}}
        unknown, unconfirmed = ['command_cursor'], {'command_cursor': {'value': 40}}
        disp, where = {48: Counter({40: 9, 48: 3}), 52: Counter({128: 2})}, {('disp', 48, 48): {'sub_A'}, ('disp', 52, 128): {'sub_B'}}
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            lm.put_reserve({'command_cursor': 48, 'command_limit': 52}, bodies, out, unknown, unconfirmed, disp, where)
        return out, unknown, unconfirmed, said.getvalue()

    def test_put(self):
        """RingAlloc's offsets over a split vote and over a unanimous wrong one, the votes against printed."""
        asm = RING.split(' ; ')
        out, unknown, unconfirmed, said = self.put({'sub_8253E260': asm})
        self.assertEqual((out['command_cursor']['value'], out['command_limit']['value']), (40, 44))
        self.assertEqual((unknown, unconfirmed), ([], {}))
        self.assertIn('48 in sub_A', said)
        self.assertIn('128 in sub_B', said)

    def test_two_readings(self):
        asm = RING.split(' ; ')
        out, unknown, _, said = self.put({'sub_1': asm, 'sub_2': [i.replace('44(', '52(') for i in asm]})
        self.assertEqual((out['command_limit']['value'], unknown), (128, ['command_cursor']))
        self.assertIn('2 readings, none taken', said)

    def test_committed(self):
        """The two fields of every committed layout, as each title's own RingAlloc has them."""
        found = {}
        for path in sorted((ROOT / 'titles').glob('*/d3d_layout.json')):
            fields = json.loads(path.read_text(encoding='utf-8'))['fields']
            found[path.parent.name] = tuple(fields.get(f, {}).get('value') for f in ('command_cursor', 'command_limit'))
        self.assertGreater(len(found), 12)
        own = {'sonic06': (40, 44), 'tdu': (40, 44), 'nfsmw': (0, 4)}
        self.assertEqual(found, {t: own.get(t, (48, 52)) for t in found})


if __name__ == '__main__':
    unittest.main()
