"""D3D_TextureLevelBytes' form read from generated code (tools/d3d_level_bytes.py): the binding of the code's own form
accepted, the other one refused with the native to use, a code of no form read refused whatever the binding, a binding
on no address refused, a self-test case only reported, an address of another folder not checked; on this machine's
generated code when it is here, every title's function has a form, the older one on Test Drive Unlimited and Need for
Speed: Most Wanted only."""
import pathlib
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_level_bytes  # noqa: E402
import d3d_texture_models  # noqa: E402
import d3d_textures  # noqa: E402

BY_KIND = ['li r8,256', 'subfic r7,r26,0', 'subfe r7,r7,r7', 'blr']
ALWAYS = ['li r8,256', 'rlwinm r10,r10,5,0,26', 'blr']


def function(address, asm):
    return '\n'.join(['DEFINE_REX_FUNC(sub_%08X) {' % address] + ['\t// ' + i for i in asm] + ['}', ''])


class Checks(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name)
        self.generated = self.root / 'generated'
        self.generated.mkdir()
        (self.generated / 'title_recomp.0.cpp').write_text(
            function(0x82000000, BY_KIND) + function(0x82000100, ALWAYS) + function(0x82000200, ['li r3,0', 'blr']),
            encoding='utf-8')
        shapes = d3d_level_bytes.SHAPES
        self.addCleanup(setattr, d3d_level_bytes, 'SHAPES', shapes)
        d3d_level_bytes.SHAPES = {d3d_textures.digest(0x82000000, BY_KIND, {}): 'kByKind',
                                  d3d_textures.digest(0x82000100, ALWAYS, {}): 'kAlways32'}

    def check(self, text):
        source = self.root / 'natives.cpp'
        source.write_text(text, encoding='utf-8')
        return d3d_level_bytes.check_binds('title', str(self.generated), [source])

    def test_own_forms(self):
        errors, notes, checked = self.check(
            '// ANY360_XDK_BIND(82000100, D3dState<TextureLevelBytes>)\n'
            'ANY360_XDK_BIND(82000000, D3dState<any360::host::d3d_state::TextureLevelBytes>)\n'
            'ANY360_XDK_BIND(82000100, D3dState<any360::host::d3d_state::TextureLevelBytes32>)\n')
        self.assertEqual((errors, notes, checked), ([], [], 2))

    def test_wrong_forms(self):
        errors, _, checked = self.check('ANY360_XDK_BIND(82000100, D3dState<TextureLevelBytes>)\n'
                                        'ANY360_MODULE_XDK_BIND(82000000,\n    D3dState<TextureLevelBytes32>)\n')
        self.assertEqual(checked, 2)
        self.assertEqual(len(errors), 2)
        self.assertIn('natives.cpp:1: error: title: sub_82000100 is bound TextureLevelBytes,', errors[0])
        self.assertTrue(errors[0].endswith('kAlways32: use TextureLevelBytes32'))
        self.assertIn('natives.cpp:3: error: title: sub_82000000 is bound TextureLevelBytes32,', errors[1])
        self.assertTrue(errors[1].endswith('kByKind: use TextureLevelBytes'))

    def test_no_form(self):
        for native in ('TextureLevelBytes', 'TextureLevelBytes32'):
            errors, _, _ = self.check('ANY360_XDK_BIND(82000200, D3dState<%s>)\n' % native)
            self.assertEqual(len(errors), 1)
            self.assertIn('no form read: leave it unbound', errors[0])

    def test_no_address(self):
        errors, _, _ = self.check('ANY360_XDK_BIND(kLevel, D3dState<TextureLevelBytes>)\n')
        self.assertEqual(len(errors), 1)
        self.assertIn('no address that can be read', errors[0])

    def test_other_bindings(self):
        errors, notes, checked = self.check('ANY360_XDK_BIND(82000100, D3dState<TextureDimensions>)\n'
                                            'ANY360_XDK_BIND(88000000, D3dState<TextureLevelBytes>)\n')
        self.assertEqual((errors, checked), ([], 0))
        self.assertIn('sub_88000000 is not in', notes[0])

    def test_self_test_case(self):
        for original in ('__imp__sub_82000100', 'sub_82000100', 'TITLE_ORIGINAL(82000100)'):
            errors, notes, checked = self.check('ANY360_XDK_BIND(82000000, KIND(TextureLevelBytes))\n'
                                                'ANY360_D3D_CASE(level, "Level bytes", %s, '
                                                'State<xs::TextureLevelBytes, cs::TextureLevelInputs>);\n' % original)
            self.assertEqual((errors, checked), ([], 1))
            self.assertEqual(len(notes), 1)
            self.assertIn('sub_82000100 takes TextureLevelBytes,', notes[0])


class Titles(unittest.TestCase):
    def test_forms(self):
        older = {'tdu': 0x826710D0, 'nfsmw': 0x82588068}
        seen = 0
        for title in d3d_level_bytes.titles_of([]):
            for generated in d3d_texture_models.folders(title):
                for address, _, shape, form in d3d_level_bytes.found_in(str(generated)):
                    seen += 1
                    self.assertEqual(form, 'kAlways32' if older.get(title) == address else 'kByKind',
                                     '%s %s sub_%08X %s' % (title, generated.name, address, shape))
        if not seen:
            self.skipTest("no title's generated code is here")


if __name__ == '__main__':
    unittest.main()
