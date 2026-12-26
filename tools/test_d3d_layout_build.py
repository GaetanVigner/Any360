#!/usr/bin/env python3
"""any360_d3d_layout (layer/host/rexglue/cmake/any360_d3d_layout.cmake) in a build of its own: an executable's objects and
a guest DLL module's that include the d3d_layout.h it makes. The header fresh, nothing done again without a change, made
again when the layout changes, refused when a function it was read from changes or when the folder is another module's,
with a title Any360 has no layout of, with a d3d_layout.h left in the title's src/. A native bound on a field the layout
lacks is a warning, gone once the layout has it. How DrawVerticesUP ends is in the header, follows the generated code, and
stops the build of a target that binds it when it cannot be read.

    ANY360_CMAKE, ANY360_NINJA, ANY360_CXX: the build's programs; ANY360_TEST_DIR: where the test's folders go.
"""
import json
import os
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_layout_code  # noqa: E402
import test_d3d_draw_up as draws  # noqa: E402

PROJECT = '''cmake_minimum_required(VERSION 3.21)
project(title CXX)
set(CMAKE_CXX_STANDARD 23)
include("@ROOT@/layer/host/rexglue/cmake/xaudio_vmaddfp_check.cmake")
include("@ROOT@/layer/host/rexglue/cmake/any360_d3d_layout.cmake")
set(ANY360_D3D_LAYOUT_TITLES "${CMAKE_CURRENT_SOURCE_DIR}/titles" CACHE INTERNAL "" FORCE)
include_directories("@ROOT@/layer/xdk/include" "@ROOT@/layer/sys/include")
add_library(title OBJECT src/title.cpp)
target_compile_definitions(title PRIVATE LAYOUT=alpha_d3d::kLayout)
any360_d3d_layout(title alpha "${CMAKE_CURRENT_SOURCE_DIR}/generated/default")
add_library(module OBJECT src/module.cpp)
target_compile_definitions(module PRIVATE LAYOUT=beta_d3d::kLayout)
any360_d3d_layout(module beta "${CMAKE_CURRENT_SOURCE_DIR}/generated/${MODULE_FOLDER}")
'''
SOURCE = '''#include "d3d_layout.h"
unsigned Device() { return LAYOUT.device_bytes; }
'''
FUNCTION = 'DEFINE_REX_FUNC(%s) {\n\t// lwz r11,%d(r3)\n\tx();\n\t// blr\n\treturn;\n}\n'


class Build(unittest.TestCase):
    def setUp(self):
        self.dir = Path(os.environ['ANY360_TEST_DIR']) / 'd3d_layout_build' / self._testMethodName
        shutil.rmtree(self.dir, ignore_errors=True)
        (self.dir / 'src').mkdir(parents=True)
        (self.dir / 'CMakeLists.txt').write_text(PROJECT.replace('@ROOT@', ROOT.as_posix()), encoding='utf-8')
        for name in ('title', 'module'):
            (self.dir / 'src' / f'{name}.cpp').write_text(SOURCE, encoding='utf-8')
        self.code('default', sub_82000000=8, sub_82000010=12)
        self.code('update', sub_88000000=16)
        self.layout('alpha', 'default', 'sub_82000000', 21000)
        self.layout('beta', 'update', 'sub_88000000', 23000)

    def code(self, folder, **functions):
        path = self.dir / 'generated' / folder / f'{folder}_recomp.0.cpp'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('\n'.join(FUNCTION % f for f in functions.items()), encoding='utf-8')

    def layout(self, title, folder, function, device_bytes, **fields):
        path = self.dir / 'titles' / title / 'd3d_layout.json'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps({
            'fields': {f: {'value': v, 'reference': 22784, 'functions': [function]}
                       for f, v in {'device_bytes': device_bytes, **fields}.items()}, 'unknown': [],
            'code': d3d_layout_code.digests([self.dir / 'generated' / folder], [function])}), encoding='utf-8')

    def run_cmake(self, *args):
        run = subprocess.run([os.environ['ANY360_CMAKE'], *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return run.returncode, ' '.join(run.stdout.split())

    def configure(self, module_folder='update'):
        return self.run_cmake('-S', str(self.dir), '-B', str(self.dir / 'out'), '-G', 'Ninja',
                              '-DCMAKE_MAKE_PROGRAM=' + os.environ['ANY360_NINJA'], '-DCMAKE_CXX_COMPILER=' + os.environ['ANY360_CXX'],
                              '-DCMAKE_CXX_COMPILER_WORKS=1', '-DPython3_EXECUTABLE=' + sys.executable,
                              '-DMODULE_FOLDER=' + module_folder)

    def build(self, ok=True):
        code, said = self.run_cmake('--build', str(self.dir / 'out'))
        self.assertEqual(code == 0, ok, said)
        return said

    def header(self, target='title'):
        return self.dir / 'out' / 'any360_d3d_layout' / target / 'd3d_layout.h'

    def fresh(self):
        code, said = self.configure()
        self.assertEqual(code, 0, said)
        said = self.build()
        self.assertNotIn('warning:', said)

    def test_fresh_then_nothing_to_do(self):
        self.fresh()
        self.assertIn('l.device_bytes = 21000u;', self.header().read_text(encoding='utf-8'))
        self.assertIn('l.device_bytes = 23000u;', self.header('module').read_text(encoding='utf-8'))
        self.assertIn('no work to do', self.build())

    def test_stale_replaced(self):
        self.fresh()
        self.layout('alpha', 'default', 'sub_82000000', 21004)
        said = self.build()
        self.assertIn('l.device_bytes = 21004u;', self.header().read_text(encoding='utf-8'))
        self.assertIn('title.cpp', said)
        self.assertNotIn('module.cpp', said)

    def test_changed_function_refused(self):
        self.fresh()
        self.code('default', sub_82000000=8, sub_82000010=20)
        self.build()
        self.code('default', sub_82000000=24, sub_82000010=20)
        self.assertRegex(self.build(ok=False), r'of 1 functions, 1 changed \(sub_82000000\)')
        self.assertFalse(self.header().exists())
        self.build(ok=False)
        self.code('default', sub_82000000=8, sub_82000010=20)
        self.build()
        self.assertTrue(self.header().exists())

    def test_another_modules_folder_refused(self):
        code, said = self.configure('default')
        self.assertEqual(code, 0, said)
        self.assertIn("Name the generated folder of the module that holds the title's D3D runtime", self.build(ok=False))
        self.assertFalse(self.header('module').exists())

    def test_no_layout(self):
        path = self.dir / 'titles' / 'alpha' / 'd3d_layout.json'
        path.unlink()
        code, said = self.configure()
        self.assertEqual(code, 0, said)
        self.assertIn('d3d_layout_map.py alpha', said)
        self.assertRegex(self.build(), r'warning: .*no titles/alpha/d3d_layout\.json')
        text = self.header().read_text(encoding='utf-8')
        self.assertIn('l.device_bytes = 0xFFFFFFFFu;', text)
        self.assertNotRegex(text, r'l\.(?!variant)\S+ = \d+u;')
        self.layout('alpha', 'default', 'sub_82000000', 21000)
        self.build()
        self.assertIn('l.device_bytes = 21000u;', self.header().read_text(encoding='utf-8'))

    def test_draw_vertices_up(self):
        def draw(asm, tail=('blr',)):
            path = self.dir / 'generated' / 'default' / 'default_recomp.1.cpp'
            path.write_text(draws.function(0x82002000, asm) + draws.function(0x82000400, tail), encoding='utf-8')
        source = self.dir / 'src' / 'title.cpp'
        draw(draws.plain(0x82002000))
        bound = ('#define ANY360_XDK_BIND(address, handler)\n'
                 'ANY360_XDK_BIND(82002000, D3dState<xs::DrawVerticesUp>)\n' + SOURCE)
        source.write_text(bound, encoding='utf-8')
        code, said = self.configure()
        self.assertEqual(code, 0, said)
        said = self.build(ok=False)
        self.assertIn('no source sets d3d_state::g_begin_vertices to sub_82000100', said)
        self.assertIn('no source sets d3d_state::g_vertex_copy to sub_82000200', said)
        source.write_text(bound + 'namespace xs { void (*g_begin_vertices)(); void (*g_vertex_copy)(); }\n'
                          'static void sub_82000100() {}\nstatic void sub_82000200() {}\n'
                          'void Set() {\n  xs::g_begin_vertices = &sub_82000100;\n  xs::g_vertex_copy = &sub_82000200;\n}\n',
                          encoding='utf-8')
        said = self.build()
        self.assertEqual(said.count('warning:'), 1, said)
        self.assertRegex(said, r"title\.cpp:2: warning: title: sub_82002000 is bound to D3dState<xs::DrawVerticesUp>, but the "
                               r"title's layout does not have begin_end, command_cursor:")
        self.layout('alpha', 'default', 'sub_82000000', 21000, begin_end=13076, command_cursor=48)
        said = self.build()
        self.assertNotIn('warning:', said)
        self.assertIn('title: 0 D3D bindings on a field its layout leaves unread', said)
        self.assertIn('D3dDrawUpEnd::kPlain, 0u, nullptr}', self.header().read_text(encoding='utf-8'))
        self.assertNotIn('l.draw_up', self.header('module').read_text(encoding='utf-8'))
        self.assertIn('no work to do', self.build())
        draw(draws.tailed(0x82002000))
        self.assertIn('title: 1 DrawVerticesUP form checked', self.build())
        self.assertIn('D3dDrawUpEnd::kTail, 10808u, nullptr}', self.header().read_text(encoding='utf-8'))
        draw(draws.tailed(0x82002000), ('li r3,1', 'blr'))
        for _ in range(2):
            self.assertIn('which is not a lone blr and is not bound', self.build(ok=False))
        draw(draws.tailed(0x82002000, bit='rlwinm. r10,r10,0,0,25'))
        self.assertIn('of no DrawVerticesUP form read', self.build(ok=False))
        source.write_text(SOURCE, encoding='utf-8')
        self.build()

    def test_the_titles_own_header(self):
        self.fresh()
        own = self.dir / 'src' / 'd3d_layout.h'
        own.write_text('#pragma once\n', encoding='utf-8')
        self.assertRegex(self.build(ok=False), r'would not use it: remove \S*src/d3d_layout\.h')
        code, said = self.configure()
        self.assertNotEqual(code, 0)
        own.unlink()
        self.assertEqual(self.configure()[0], 0)
        self.build()


if __name__ == '__main__':
    unittest.main()
