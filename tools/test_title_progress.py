#!/usr/bin/env python3
"""tools/title_progress.py: a system call counts as on any360::sys when the port binds it and
a plain launch uses it, not when Any360 has it.

    python -I tools/test_title_progress.py
"""
import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import inventory
import title_progress as tp

EXPORTS = {'NtClose': 'files', 'XamInputGetState': 'input', 'XamInputSetState': 'input'}
SYSTEM = '#define ANY360_REXGLUE_SKIP_XamInputGetState\n#include "any360/host/system_exports.inc"\n'
NATIVE = {'any360': 'native', 'reference': 'implemented'}


def bound(*texts):
    return tp.bound_calls(texts, EXPORTS, {'VdInitializeEngines'})


class Bound(unittest.TestCase):
    def test_what_a_port_binds(self):
        self.assertEqual(bound(SYSTEM), {'NtClose', 'XamInputSetState'})
        self.assertEqual(bound('ANY360_REXGLUE_GRAPHICS_EXPORTS()\nANY360_REXGLUE_BIND_GRAPHICS(VdSwap)\n'),
                         {'VdInitializeEngines', 'VdSwap'})
        self.assertEqual(bound('// ANY360_REXGLUE_GRAPHICS_EXPORTS()\n/* any360_VdSwap(ctx, base); */'), set())

    def test_an_override_of_the_port_that_calls_any360(self):
        self.assertEqual(bound('REX_HOOK_RAW(__imp__VdSwap) { any360_VdSwap(ctx, base); }'), {'VdSwap'})
        self.assertEqual(bound('REX_HOOK_RAW(__imp__VdSwap) { Runtime(ctx, base); }'), set())
        locked = '#define LOCKED(name) any360_##name(ctx, base);\nLOCKED(XamInputGetState)\n'
        self.assertEqual(bound(SYSTEM, locked), set(EXPORTS))

    def test_the_defaults_of_a_launch(self):
        every = set(tp.SYSTEM_GROUPS)
        gpu = 'REXCVAR_DEFINE_BOOL(any360_gpu, {}, "GPU",\nREXCVAR_DEFINE_BOOL(any360_gpu_embed, true, "GPU",'
        self.assertEqual(tp.defaults(['SetDefaultSystemGroups("all");', gpu.format('true')]), (every, True))
        self.assertEqual(tp.defaults(['SetDefaultSystemGroups("files, xam");']), ({'files', 'xam'}, False))
        self.assertEqual(tp.defaults(['// SetDefaultSystemGroups("all");\nSetDefaultSystemGroups("none");']), (set(), False))
        self.assertEqual(tp.defaults([gpu.format('false')]), (set(), False))

    def test_steps(self):
        steps = tp.any360_steps()
        self.assertEqual([n for n, _, _ in steps], list(range(17)))
        self.assertTrue(all(what and state for _, what, state in steps))
        links = [link for _, _, state in steps for link in re.findall(r'\]\((.*?)\)', state)]
        self.assertTrue(links and all(link.startswith('https://') for link in links))

    def test_states(self):
        def state(call, group='files', is_bound=True, bindable=True, gfx=True):
            return tp.call_state(call, group, is_bound, bindable, {'files'}, gfx)
        self.assertEqual(state(NATIVE), 'any360')
        self.assertEqual(state(NATIVE, 'input'), 'opt-in')
        self.assertEqual(state(NATIVE, is_bound=False), 'ready')
        self.assertEqual(state(NATIVE, 'video'), 'any360')
        self.assertEqual(state(NATIVE, 'video', gfx=False), 'opt-in')
        self.assertEqual(state(NATIVE, 'video', is_bound=False, bindable=False), 'unbound')
        self.assertEqual(state({'any360': 'missing', 'reference': 'implemented'}, is_bound=False), 'runtime')
        self.assertEqual(state({'reference': 'stub'}), 'stub')
        self.assertEqual(state({}), 'missing')

    def test_a_library_function_outside_the_library_ranges(self):
        def row(address, kind, state, macro=''):
            return {'address': address, 'module': 'code 826xxxxx', 'kind': kind, 'state': state, 'macro': macro}
        rows = tp.outside_ranges([
            row('826FE5C0', 'game', 'native', 'ANY360_XDK_BIND'), row('82100000', 'game', 'recompiled'),
            row('82200000', 'game', 'native', 'SONIC_BIND'), row('82300000', 'game', 'recompiled'),
            row('82400000', 'middleware', 'middleware')], {0x82100000: 'floor', 0x82400000: 'inflate'}, {})
        self.assertEqual([(r['kind'], r['state'], r['module'] == tp.OUTSIDE) for r in rows], [
            ('library', 'native', True), ('library', 'library', True), ('game', 'native', False),
            ('game', 'recompiled', False), ('middleware', 'middleware', False)])

    def test_an_engine_function_is_neither_game_nor_library(self):
        seed = [{'name': 'Lionhead Clamp', 'engine': {'name': 'lionhead'}, 'titles': {'fable2': '0x82C5F2D8'}},
                {'name': 'floor', 'titles': {'fable2': '0x8222C3E8'}}]
        engines = tp.engine_names('fable2', seed)
        self.assertEqual(engines, {0x82C5F2D8: 'lionhead'})
        rows = [{'address': a, 'module': 'game', 'kind': 'game', 'state': s, 'macro': m} for a, s, m in (
            ('82C5F2D8', 'recompiled', ''), ('82C60180', 'native', 'ANY360_ENGINE_BIND_LIONHEAD_CLAMP'), ('8222C3E8', 'native', ''))]
        names = {0x82C5F2D8: 'Lionhead Clamp', 0x8222C3E8: 'floor'}
        self.assertEqual([(r['kind'], r['state'], r['module']) for r in tp.outside_ranges(rows, names, engines)], [
            ('engine', 'recompiled', 'lionhead engine'), ('engine', 'native', 'lionhead engine'), ('library', 'native', tp.OUTSIDE)])

    def test_a_rewrite_of_the_port_is_game_code(self):
        define = 'extern "C" void sub_{}(PPCContext& __restrict ctx, uint8_t* base) {{\n  {}\n}}\n'
        bound = inventory.bindings_in([('own.cpp', define.format('82284448', 'Search(ctx, base);')
                                        + 'ANY360_XDK_BOUND(82284448, Fable2IdSearch)\n'),
                                       ('trace.cpp', define.format('8220BDD8', '__imp__sub_8220BDD8(ctx, base);')),
                                       ('other.cpp', '// ANY360_XDK_BOUND(82100000, Gone)\nANY360_XDK_BOUND(82200000, Elsewhere)\n'),
                                       ('native.cpp', define.format('8868D830', 'xdk::KIND(SetIndices)(ctx, base, &__imp__sub_8868D830);')
                                        + 'ANY360_XDK_BOUND(8868D830, KIND(SetIndices))\n')])
        self.assertEqual({a: b['handler'] for a, b in bound.items()}, {0x82284448: 'Fable2IdSearch', 0x8868D830: 'KIND'})
        row = {'address': '82284448', 'module': 'game', 'kind': 'game', 'state': 'native', 'macro': bound[0x82284448]['macro']}
        self.assertEqual(tp.outside_ranges([row], {}, {})[0]['kind'], 'game')

    def test_a_small_share_does_not_read_as_none(self):
        self.assertEqual([tp.percent(n, 45907) for n in (0, 2, 5, 276)], ['0%', '<0.01%', '0.01%', '0.6%'])

    def test_the_bindings_of_the_repository(self):
        graphics = tp.graphics_names()
        self.assertIn('VdInitializeEngines', graphics)
        self.assertIn('VdCallGraphicsNotificationRoutines', graphics)
        self.assertNotIn('VdSwap', graphics)
        self.assertIn('NtCreateFile', tp.binder_groups())


if __name__ == '__main__':
    unittest.main()
