#!/usr/bin/env python3
"""How DrawVerticesUP ends, read from generated code (tools/d3d_draw_up.py): the plain end, the end that tests a flag
and calls a function (empty or not), a changed instruction, branch or bit refused; a title's d3d_layout.h holding it; the
port's binding refused with a header that does not hold it, with a form that is not read, without the two functions it calls set, or with a function called at
the end that does something and is not bound; and, where a title's generated code is on this machine, its own form."""
import json
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_draw_up as up  # noqa: E402
import d3d_layout_header as lh  # noqa: E402

HEAD = ['mflr r12', 'bl 0x82000000', 'stwu r1,-128(r1)', 'mr r29,r7', 'mr r28,r6', 'mr r6,r29', 'mr r31,r3',
        'mr r30,r5', 'bl 0x82000100', 'cmplwi r3,0']
COPY = ['mullw r5,r30,r29', 'mr r4,r28', 'bl 0x82000200']
MOVE = ['lwz r11,13076(r31)', 'stw r11,40(r31)']
OUT = ['addi r1,r1,128', 'b 0x82000300']


def plain(at):
    return HEAD + ['beq 0x%08x' % (at + 4 * 16)] + COPY + MOVE + OUT


def tailed(at, tail=0x82000400, bit='rlwinm. r10,r10,0,0,24', skip=0):
    out = at + 4 * 21
    return HEAD + ['beq 0x%08x' % out] + COPY + ['lbz r10,10808(r31)'] + MOVE + [
        bit, 'bne 0x%08x' % (out + skip), 'mr r3,r31', 'bl 0x%08x' % tail] + OUT


def function(address, asm):
    return '\n'.join(['DEFINE_REX_FUNC(sub_%08X) {' % address] + ['\t// ' + i for i in asm] + ['}', ''])


class Forms(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name)
        self.generated = self.root / 'generated'
        self.generated.mkdir()
        wrong = plain(0x82006000)
        wrong[11] = 'mullw r5,r30,r28'
        self.write({0x82001000: plain(0x82001000), 0x82002000: tailed(0x82002000),
                    0x82003000: tailed(0x82003000, 0x82000500), 0x82004000: tailed(0x82004000, bit='rlwinm. r10,r10,0,0,25'),
                    0x82005000: tailed(0x82005000, skip=4), 0x82006000: wrong,
                    0x82007000: tailed(0x82007000, 0x82000600),
                    0x82000400: ['blr'], 0x82000500: ['li r3,1', 'blr']})

    def write(self, functions):
        (self.generated / 'title_recomp.0.cpp').write_text(''.join(function(a, b) for a, b in functions.items()),
                                                           encoding='utf-8')

    def form(self, address):
        return up.read_form(str(self.generated), address)

    def test_forms(self):
        self.assertEqual(self.form('82001000'), up.Form('82000100', '82000200', None, None, False))
        self.assertEqual(self.form('82002000'), up.Form('82000100', '82000200', 10808, '82000400', True))
        self.assertEqual(self.form('82003000'), up.Form('82000100', '82000200', 10808, '82000500', False))
        self.assertEqual([up.expression(self.form(a)) for a in ('82001000', '82002000', '82003000')],
                         ['{any360::xdk::D3dDrawUpEnd::kPlain, 0u, nullptr}',
                          '{any360::xdk::D3dDrawUpEnd::kTail, 10808u, nullptr}',
                          '{any360::xdk::D3dDrawUpEnd::kTail, 10808u, &sub_82000500}'])

    def test_find(self):
        folder = str(self.generated)
        with self.assertRaisesRegex(ValueError, 'sub_82000600'):
            up.find(folder)
        self.write({0x82001000: plain(0x82001000), 0x82002000: tailed(0x82002000), 0x82000400: ['blr']})
        self.assertEqual(set(up.find(folder)), {'82001000', '82002000'})
        self.assertIsNone(up.title_form(folder))  # two that end differently
        self.write({0x82002000: tailed(0x82002000), 0x82000400: ['blr']})
        self.assertEqual(up.title_form(folder), self.form('82002000'))
        self.write({0x82000400: ['blr']})
        self.assertIsNone(up.title_form(folder))

    def test_header(self):
        folder = str(self.generated)
        for functions, line, declared in (
                ({0x82001000: plain(0x82001000)}, 'l.draw_up = {any360::xdk::D3dDrawUpEnd::kPlain, 0u, nullptr};', False),
                ({0x82002000: tailed(0x82002000), 0x82000400: ['blr']},
                 'l.draw_up = {any360::xdk::D3dDrawUpEnd::kTail, 10808u, nullptr};', False),
                ({0x82003000: tailed(0x82003000, 0x82000500), 0x82000500: ['li r3,1', 'blr']},
                 'l.draw_up = {any360::xdk::D3dDrawUpEnd::kTail, 10808u, &sub_82000500};', True)):
            self.write(functions)
            text = lh.title_header('none', generated=folder)
            self.assertIn(line, text)
            self.assertTrue(up.GIVEN.search(text))
            self.assertEqual('extern "C" void sub_82000500(PPCContext& __restrict ctx, uint8_t* base);' in text, declared)
        for functions in ({0x82007000: tailed(0x82007000, 0x82000600)}, {0x82000400: ['blr']}):
            self.write(functions)
            self.assertNotIn('l.draw_up', lh.title_header('none', generated=folder))
        self.assertNotIn('l.draw_up', lh.title_header('none'))

    def test_other_order(self):
        body = plain(0x82001000)
        body[3:8] = ['mr r28,r6', 'mr r6,r7', 'mr r31,r3', 'mr r30,r5', 'mr r29,r7']
        self.write({0x82001000: body})
        self.assertEqual(self.form('82001000').tail, None)

    def test_refused(self):
        for address in ('82004000', '82005000', '82006000', '82000500', '82009000'):
            self.assertIsNone(self.form(address), address)
        with self.assertRaisesRegex(ValueError, 'sub_82000600 at its end, which is not in the generated code'):
            self.form('82007000')

    SET = '  xs::g_begin_vertices = &sub_82000100;\n  xs::g_vertex_copy = &sub_82000200;\n'

    def check(self, text, header=None, set_=SET):
        """`header`: the address whose form the build's d3d_layout.h holds, '' for one that holds none, None: no header."""
        source = self.root / 'natives.cpp'
        source.write_text(text + set_, encoding='utf-8')
        sources = [source]
        if header is not None:
            path = self.root / 'build' / 'd3d_layout.h'
            path.parent.mkdir(exist_ok=True)
            path.write_text('  l.draw_up = %s;\n' % up.expression(self.form(header)) if header else '\n', encoding='utf-8')
            sources.append(path)
        return up.check_binds('title', str(self.generated), sources)

    def test_binds(self):
        def bind(address):
            return 'ANY360_XDK_BIND(%s, D3dState<xs::DrawVerticesUp>)\n' % address
        tail = 'TITLE_BIND(82000500, TheEnd)\n'
        for address, text in (('82001000', ''), ('82002000', ''), ('82003000', tail)):
            text += bind(address)
            self.assertEqual(self.check(text, address), ([], [], 1), address)
            for other in {'', '82001000', '82002000', '82003000'} - {address}:
                errors, _, _ = self.check(text, other)
                self.assertEqual(len(errors), 1, (address, other))
                self.assertIn('d3d_layout.h does not say so', errors[0])
                self.assertIn('any360_d3d_layout(title <title> <generated folder>)', errors[0])
        # Without a header: the reference's end.
        self.assertEqual(self.check(bind('82001000')), ([], [], 1))
        self.assertIn('the target has no d3d_layout.h', self.check(bind('82002000'))[0][0])
        # A header of the port's own, beside its source.
        own = self.root / 'd3d_layout.h'
        own.write_text('  l.draw_up = %s;\n' % up.expression(self.form('82002000')), encoding='utf-8')
        self.assertEqual(self.check(bind('82002000')), ([], [], 1))
        own.write_text('\n', encoding='utf-8')
        self.assertIn('does not say so', self.check(bind('82001000'))[0][0])
        own.unlink()
        # The end's function does something: bound, or refused.
        for text in ('', '// ' + tail, 'TITLE_CALL(82000500)\n'):
            errors, _, _ = self.check(text + bind('82003000'), '82003000')
            self.assertEqual(len(errors), 1)
            self.assertIn('calls sub_82000500 at its end, which is not a lone blr and is not bound', errors[0])
        for address, said in (('82004000', 'of no DrawVerticesUP form read: leave it unbound'),
                              ('82007000', 'sub_82000600 at its end, which is not in the generated code'),
                              ('kDrawUp', 'no address that can be read')):
            errors, _, _ = self.check(bind(address), '')
            self.assertIn(said, errors[0])
        errors, notes, checked = self.check(bind('88000000'), '')
        self.assertEqual((errors, checked), ([], 0))
        self.assertIn('sub_88000000 is not in', notes[0])
        self.assertEqual(self.check('ANY360_D3D_CASE(up, "DrawVerticesUP", __imp__sub_82002000, '
                                    'State<xs::DrawVerticesUp, cs::DrawUps>);\n', ''), ([], [], 0))

    def test_called_functions(self):
        bind = 'ANY360_XDK_BIND(82001000, D3dState<xs::DrawVerticesUp>)\n'
        begin, copy = self.SET.splitlines(True)
        for set_, missing in (('', ('g_begin_vertices', 'g_vertex_copy')), (begin, ('g_vertex_copy',)),
                              (copy, ('g_begin_vertices',)), ('// ' + begin + copy, ('g_begin_vertices',)),
                              (begin.replace('82000100', '82000200') + copy, ('g_begin_vertices',))):
            errors, _, _ = self.check(bind, set_=set_)
            self.assertEqual(len(errors), len(missing), (set_, errors))
            for name, error in zip(missing, errors):
                self.assertIn('no source sets d3d_state::%s to sub_82000%d00' % (name, 1 if 'begin' in name else 2), error)
        for set_ in ('static const bool k = (d3d_state::g_begin_vertices = &sub_82000100,\n  d3d_state::g_vertex_copy = '
                     '&sub_82000200, true);\n',
                     'g_begin_vertices = &TITLE_FUNC(82000100);\ng_vertex_copy = &TITLE_FUNC(82000200);\n'):
            self.assertEqual(self.check(bind, set_=set_), ([], [], 1))


class Titles(unittest.TestCase):
    OWN = {'sonic06': ('826FE5C0', '826FE108', '826DF680', 10808, '821E0968'),
           'tdu': ('82676C48', '82676778', '82645BF0', 10800, '82687898'),
           'simpsons': ('8244C910', '8244C450', '82A3CD80', 10940, '824605C0'),
           'mirrorsedge': ('82804DD0', '82804938', '829E37C0', None, None),
           'fable2': ('82265C98', '822060A0', '82CA2C60', None, None),
           'crackdown': ('826B9688', '826B91E0', '82ABDF90', None, None),
           'splitsecond': ('888E4418', '888E3F80', '888BC0D0', None, None)}

    def test_own_code(self):
        read = 0
        for title, (address, begin, copy, flags, tail) in self.OWN.items():
            config = next(p for p in (ROOT / 'titles' / title / f for f in ('pipeline.json', 'progress.json')) if p.exists())
            generated = json.loads(config.read_text(encoding='utf-8')).get('generated') or []
            folders = [f for f in ([generated] if isinstance(generated, str) else generated)
                       if any(pathlib.Path(f).glob('*_recomp.*.cpp'))]
            if not folders:
                continue
            read += 1
            want = up.Form(begin, copy, flags, tail, tail is not None)
            wanted = [{address: want}]
            if title == 'splitsecond':  # SKIPPER.DLL has its own copy of the runtime
                wanted.insert(0, {'980DE188': up.Form('980DDCF0', '980C6870', None, None, False)})
            self.assertEqual([found for found in map(up.find, folders) if found], wanted, title)
        if not read:
            self.skipTest('no generated code on this machine')


if __name__ == '__main__':
    unittest.main()
