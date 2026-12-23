"""D3DDevice_CreateTexture found in generated code (tools/d3d_textures.py): its normalization (branches inside, calls,
lis/addi addresses), a folder with no CreateTexture, a 52-byte header allocation in a shape not read (noted, never
bound), the bindings written for a plain and a scoped free; on this machine's generated code when it is here, every
title's build as read (Fable II's and Crackdown's addresses, Need for Speed: Most Wanted's 2005 runtime left out)."""

import json
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_textures  # noqa: E402
from test_xdk_d3d_wait import own_sources, printed  # noqa: E402


def function(address, asm):
    lines = ['DEFINE_REX_FUNC(sub_%08X) {' % address, '\tREX_FUNC_PROLOGUE();']
    for i in asm:
        lines.append('\t// ' + i)
        lines.append('\tctx.r0.u64 = 0;')
    return '\n'.join(lines + ['}', ''])


def generated_of(title):
    g = None
    for config in ('pipeline.json', 'progress.json'):
        path = ROOT / 'titles' / title / config
        if path.exists():
            g = json.loads(path.read_text(encoding='utf-8')).get('generated')
            if g:
                break
    g = g[0] if isinstance(g, list) else g
    return g if g and pathlib.Path(g).exists() else None


class Normalize(unittest.TestCase):
    def test_shapes(self):
        body = ['lis r11,-32256', 'addi r11,r11,28456', 'beq cr6,0x82000008', 'bl 0x82100000', 'bl 0x82200000',
                'lwz r3,0(r11)']
        out = d3d_textures.normalize(0x82000000, body, {0x82200000: '__savegprlr_22'})
        self.assertEqual(out, ['lis r11,A', 'addi r11,r11,B', 'beq cr6,@2', 'bl X', 'bl __savegprlr_22',
                               'lwz r3,0(r11)'])
        self.assertEqual(d3d_textures.table_of(body), 0x82006F28)

    def test_lis_alone_kept(self):
        self.assertEqual(d3d_textures.normalize(0x82000000, ['lis r4,25728', 'li r3,52'], {}),
                         ['lis r4,25728', 'li r3,52'])


class Folders(unittest.TestCase):
    def folder(self, text):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        pathlib.Path(d.name, 'title_recomp.0.cpp').write_text(text, encoding='utf-8')
        return d.name

    def test_none(self):
        build, notes = d3d_textures.recognise(self.folder(function(0x82000000, ['li r3,0', 'blr'])))
        self.assertIsNone(build)
        self.assertEqual(notes, [])
        self.assertIn('No CreateTexture', d3d_textures.bindings(None))

    def test_unknown_shape_noted(self):
        asm = ['mflr r12', 'li r3,52', 'lis r4,25728', 'bl 0x82100000', 'blr']
        build, notes = d3d_textures.recognise(self.folder(function(0x82000000, asm)))
        self.assertIsNone(build)
        self.assertEqual(len(notes), 1)
        self.assertIn('sub_82000000', notes[0])


class Bindings(unittest.TestCase):
    PLAIN = dict(function=0x82B923B8, alloc=0x8222CA28, free=0x822023F0, scope_put=0, scope_end=0, header=0x821FB520,
                 frame=224, table=0x82006F28, scope_object=0, header_alloc=0x82B923F4, base_alloc=0x82B92468,
                 mip_alloc=0x82B92494, header_call=0x82B92448, first_free=[0x82B9247C, 0],
                 second_free=[0x82B924A8, 0], header_free_tag=0x24800000, memory_free_tag=0xB1800000,
                 line_as_2d=0)

    def test_plain(self):
        text = d3d_textures.bindings(self.PLAIN)
        self.assertIn('ANY360_XDK_BIND_WITH(82B923B8, D3dCreateTexture, &kD3dTextureBuild)', text)
        self.assertIn('ANY360_D3D_TEXTURE_CASE(create_texture, "D3D CreateTexture", __imp__sub_82B923B8, '
                      'kD3dTextureBuild);', text)
        self.assertIn('&sub_8222CA28, &sub_822023F0, nullptr, nullptr, &sub_821FB520,', text)
        self.assertIn('{0x82B9247Cu, 0x00000000u}, {0x82B924A8u, 0x00000000u},', text)

    def test_left_to_the_title(self):
        # CreateTexture bound by the title's own sources: no binding, one line that says so; bound when they bind another.
        line = 'd3d_textures: CreateTexture 0x82B923B8 left to the title: its own sources bind it'
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(d3d_textures, 'recognise', return_value=(self.PLAIN, [])):
            out = pathlib.Path(folder, 'textures.cpp')
            for own, left in (('TITLE_BIND_D3D(82B923B8, CreateTextureOrOriginal)\n', True),
                              ('REX_FUNC(sub_82B923B8) {\n}\n', True), ('REX_FUNC(sub_82B923C0) {\n}\n', False)):
                with self.subTest(own):
                    arguments = ['--generated', folder, '--out', str(out)] + own_sources(self, own)
                    code, lines = printed(d3d_textures.main, arguments)
                    text = out.read_text(encoding='utf-8')
                    self.assertEqual(code, 0)
                    self.assertEqual('ANY360_XDK_BIND_WITH(82B923B8' in text, not left)
                    self.assertEqual('CreateTexture 0x82B923B8: left to the title' in text, left)
                    self.assertEqual(lines.count(line), int(left))

    def test_scoped(self):
        b = dict(self.PLAIN, free=0x82380C78, scope_put=0x82380BC0, scope_end=0x82380C78, scope_object=144,
                 first_free=[0x82000010, 0x82000014], second_free=[0x82000020, 0x82000024])
        text = d3d_textures.bindings(b)
        self.assertIn('&sub_8222CA28, nullptr, &sub_82380BC0, &sub_82380C78, &sub_821FB520,', text)
        self.assertEqual(text.count('extern "C" void sub_82380C78'), 1)


@unittest.skipUnless(generated_of('fable2') and generated_of('crackdown'), "the titles' generated code is not here")
class Titles(unittest.TestCase):
    def test_fable2(self):
        build, _ = d3d_textures.recognise(generated_of('fable2'))
        self.assertEqual((build['function'], build['alloc'], build['free'], build['header'], build['table']),
                         (0x82B923B8, 0x8222CA28, 0x822023F0, 0x821FB520, 0x82006F28))
        self.assertEqual(build['header_alloc'], 0x82B923F4)

    def test_crackdown_scoped(self):
        build, _ = d3d_textures.recognise(generated_of('crackdown'))
        self.assertEqual((build['function'], build['alloc'], build['scope_put'], build['scope_end'], build['frame']),
                         (0x826AEC58, 0x823818E0, 0x82380BC0, 0x82380C78, 304))

    @unittest.skipUnless(generated_of('nfsmw'), "Need for Speed: Most Wanted's generated code is not here")
    def test_nfsmw_left_out(self):
        build, _ = d3d_textures.recognise(generated_of('nfsmw'))
        self.assertIsNone(build)


if __name__ == '__main__':
    unittest.main()
