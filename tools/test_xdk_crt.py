"""The C runtime functions found in generated code (tools/xdk_crt.py), on generated sources written here: character
class functions of both mask shapes, a strtol core with its locale word and saved registers, entries resolved
through chains of moves to the core, the entries refused, the bindings written, --except, and the signatures file."""

import contextlib
import io
import json
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xdk_crt  # noqa: E402
import test_xdk_d3d_wait as forms  # noqa: E402

CORE, ENTRY, ATOI, BAD_END, BAD_STRING, BAD_FLAGS, OTHER = (0x82000400, 0x82000300, 0x82000200, 0x82000500,
                                                            0x82000600, 0x82000700, 0x82000800)
ISDIGIT, ISSPACE, NOT_CTYPE = 0x82000100, 0x82000140, 0x82000180

CTYPE_HEAD = ['lis r11,-32070', 'rlwinm r10,r3,1,0,30', 'addi r11,r11,17384', 'lwz r11,200(r11)', 'lhzx r11,r10,r11']
ISDIGIT_ASM = CTYPE_HEAD + ['rlwinm r3,r11,0,29,29', 'blr']
ISSPACE_ASM = CTYPE_HEAD + ['andi. r3,r11,8', 'blr']
NOT_CTYPE_ASM = ['lis r11,-32070', 'rlwinm r10,r3,2,0,29', 'addi r11,r11,17384', 'lwz r11,200(r11)',
                 'lhzx r11,r10,r11', 'andi. r3,r11,8', 'blr']
CORE_ASM = [('mflr r12', None), ('bl 0x82000f00', '__savegprlr_23'), ('stwu r1,-160(r1)', None),
            ('lis r10,-32070', None), ('lwz r10,17608(r10)', None), ('lwz r11,172(r10)', None),
            ('cmpwi cr6,r11,1', None), ('bgt cr6,0x82000424', None), ('li r3,0', None), ('blr', None)]
# _strtoi64(string, end, base) -> the core with the locale in r3, the arguments moved up and flags 0.
ENTRY_ASM = ['mr r11,r3', 'lis r10,-32070', 'mr r6,r5', 'mr r5,r4', 'addi r3,r10,17608', 'li r7,0', 'mr r4,r11',
             'b 0x%08x' % CORE]
ATOI_ASM = ['li r5,10', 'li r4,0', 'b 0x%08x' % ENTRY]


def function(address, asm):
    lines = ['DEFINE_REX_FUNC(sub_%08X) {' % address, '\tREX_FUNC_PROLOGUE();']
    for i in asm:
        ins, helper = i if isinstance(i, tuple) else (i, None)
        lines.append('\t// ' + ins)
        lines.append('\t%s(ctx, base);' % helper if helper else '\tctx.r0.u64 = 0;')
    return '\n'.join(lines + ['}', ''])


def signatures():
    core = [[i, h] for i, h in CORE_ASM]
    return {'functions': [{'kind': 'strtol', 'sha256': xdk_crt.digest(xdk_crt.normalize(CORE, core)),
                           'registers': [4, 5, 6, 7]}],
            'character_class': [{'sha256': xdk_crt.digest(xdk_crt.ctype_lines(xdk_crt.normalize(
                ISDIGIT, [[i, None] for i in ISDIGIT_ASM]))[0])}]}


class XdkCrtTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, functions):
        (self.dir / 'title_init.cpp').write_text('')
        (self.dir / 'title_recomp.0.cpp').write_text(''.join(function(a, asm) for a, asm in sorted(functions)))

    def family(self):
        return [(ISDIGIT, ISDIGIT_ASM), (ISSPACE, ISSPACE_ASM), (NOT_CTYPE, NOT_CTYPE_ASM), (CORE, CORE_ASM),
                (ENTRY, ENTRY_ASM), (ATOI, ATOI_ASM),
                (BAD_END, ['li r5,4', 'b 0x%08x' % CORE]),
                (BAD_STRING, ['li r4,16', 'b 0x%08x' % CORE]),
                (BAD_FLAGS, ['li r7,2', 'b 0x%08x' % CORE]),
                (OTHER, ['add r4,r4,r5', 'b 0x%08x' % CORE])]

    def found(self):
        return {a: (k, p) for a, k, p in xdk_crt.recognise(str(self.dir), signatures())}

    def test_character_classes(self):
        self.write(self.family())
        found = self.found()
        self.assertEqual(found[ISDIGIT], ('ctype', {'locale': 0x82BA43E8, 'mask': 4}))
        self.assertEqual(found[ISSPACE], ('ctype', {'locale': 0x82BA43E8, 'mask': 8}))
        self.assertNotIn(NOT_CTYPE, found)

    def test_helper_after_function(self):
        helper = '\n'.join(['DEFINE_REX_FUNC(__savevmx_98) {', '\tREX_FUNC_PROLOGUE();', '\t// li r11,-480',
                            '\tctx.r11.s64 = -480;', '\t// stvx128 v98,r11,r12', '}', ''])
        (self.dir / 'title_recomp.0.cpp').write_text(function(ISDIGIT, ISDIGIT_ASM) + helper +
                                                     function(ISSPACE, ISSPACE_ASM))
        bodies = {a: [i for i, _ in b] for a, b in xdk_crt.functions(str(self.dir))}
        self.assertEqual(sorted(bodies), [ISDIGIT, ISSPACE])
        self.assertEqual(bodies[ISDIGIT], ISDIGIT_ASM)
        found = self.found()
        self.assertEqual(found[ISDIGIT], ('ctype', {'locale': 0x82BA43E8, 'mask': 4}))

    def test_known_missing(self):
        database = [{'name': 'isdigit', 'any360': 'native', 'note': 'bound by tools/xdk_crt.py',
                     'titles': {'one': '0x%08X' % ISDIGIT, 'two': '0x82000000'}},
                    {'name': 'atoi', 'any360': 'native', 'note': 'bound by tools/xdk_crt.py',
                     'titles': {'one': '0x82F00100', 'two': '0x82F00200'}},
                    {'name': 'sqrt', 'any360': 'native', 'note': 'bound by hand', 'titles': {'one': '0x82F00300'}}]
        found = [(ISDIGIT, 'ctype', {})]
        seen = {ISDIGIT, 0x82F00100, 0x82F00200, 0x82F00300}
        self.assertEqual(xdk_crt.known_missing(found, seen, database), [(0x82F00100, 'atoi')])
        self.assertEqual(xdk_crt.known_missing(found, {ISDIGIT}, database), [])
        self.assertEqual(xdk_crt.known_missing([], seen, database), [])

    def test_lost_since_last_run(self):
        out = self.dir / 'out' / 'crt.cpp'
        source = self.dir / 'title_recomp.0.cpp'
        for text, lost in ((function(ISDIGIT, ISDIGIT_ASM) + function(ISSPACE, ISSPACE_ASM), False),
                           (function(ISDIGIT, ISDIGIT_ASM), True)):
            source.write_text(text)
            error = io.StringIO()
            with contextlib.redirect_stderr(error), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(xdk_crt.main(['--generated', str(self.dir), '--out', str(out)]), 0)
            self.assertEqual('LOST' in error.getvalue(), lost)
            self.assertEqual('0x%08X' % ISSPACE in error.getvalue(), lost)

    def test_core(self):
        self.write(self.family())
        kind, build = self.found()[CORE]
        self.assertEqual(kind, 'strtol core')
        self.assertEqual(build, {'locale_pointer': 0x82BA44C8, 'wide64': False, 'registers': [4, 5, 6, 7],
                                 'base': 0, 'flags': 0, 'save_first': 23})

    def test_entries_through_moves(self):
        self.write(self.family())
        found = self.found()
        self.assertEqual(found[ENTRY][0], 'strtol entry')
        self.assertEqual(found[ENTRY][1]['registers'], [3, 4, 5, None])
        self.assertEqual((found[ENTRY][1]['base'], found[ENTRY][1]['flags']), (0, 0))
        self.assertEqual(found[ATOI][1]['registers'], [3, None, None, None])
        self.assertEqual((found[ATOI][1]['base'], found[ATOI][1]['flags']), (10, 0))
        self.assertEqual(found[ATOI][1]['locale_pointer'], 0x82BA44C8)

    def test_entries_refused(self):
        self.write(self.family())
        found = self.found()
        for address in (BAD_END, BAD_STRING, BAD_FLAGS, OTHER):
            self.assertNotIn(address, found)

    def test_core_without_locale_argument(self):
        # Split/Second's SKIPPER.DLL: the core takes the string first (no locale), strtol sets the flags alone and atoi
        # goes through strtol, merged with the register save helper after it; both entries' arguments end in the
        # core's registers.
        sig = signatures()
        sig['functions'][0]['registers'] = [3, 4, 5, 6]
        self.write([(CORE, CORE_ASM), (ENTRY, ['li r6,0', 'b 0x%08x' % CORE]),
                    (ATOI, ATOI_ASM + ['li r11,-32', 'stvx v30,r11,r12', 'blr'])])
        found = {a: (k, p) for a, k, p in xdk_crt.recognise(str(self.dir), sig)}
        self.assertEqual(found[ENTRY][1]['registers'], [3, 4, 5, None])
        self.assertEqual((found[ENTRY][1]['base'], found[ENTRY][1]['flags']), (0, 0))
        self.assertEqual(found[ATOI][1]['registers'], [3, None, None, None])
        self.assertEqual((found[ATOI][1]['base'], found[ATOI][1]['flags']), (10, 0))

    def test_split_second_core_signatures(self):
        # The one body of SKIPPER.DLL and SPLITSECOND1.DLL has a signature a module: the low half of the locale
        # pointer's address, in a load, is part of the hash.
        sig = {s['from']: s for s in xdk_crt.load_signatures()['functions']}
        for source in ('splitsecond 0x980CD338', 'splitsecond 0x888BFB10'):
            self.assertEqual((sig[source]['kind'], sig[source]['length'], sig[source]['registers']),
                             ('strtol', 187, [3, 4, 5, 6]))

    def test_svr2009_core_signature(self):
        # Crackdown's core in another order of instructions, the locale loaded through its lis: the same arguments.
        sig = {s['from']: s for s in xdk_crt.load_signatures()['functions']}
        svr, crackdown = sig['svr2009 0x825801A8'], sig['crackdown 0x82ABB320']
        self.assertEqual((svr['kind'], svr['length'], svr['registers']), ('strtol', 188, crackdown['registers']))

    def test_core_without_locale(self):
        asm = [('mr r10,r3', None) if i[0] == 'lwz r10,17608(r10)' else i for i in CORE_ASM]
        self.write([(CORE, asm)])
        sig = signatures()
        sig['functions'][0]['sha256'] = xdk_crt.digest(xdk_crt.normalize(CORE, [[i, h] for i, h in asm]))
        with self.assertRaises(xdk_crt.Unrecognised):
            xdk_crt.recognise(str(self.dir), sig)

    def test_render_and_except(self):
        self.write(self.family())
        found = xdk_crt.recognise(str(self.dir), signatures())
        text = xdk_crt.render(found)
        self.assertIn('static const ::any360::xdk::CrtCtypeBuild kCtype_82000100{0x82BA43E8, 0x4};', text)
        self.assertIn('ANY360_XDK_BIND_WITH(82000100, CrtCtypeNative, &kCtype_82000100)', text)
        self.assertIn('kParse_82000400{0x82BA44C8, false, 4, 5, 6, 7, 0u, 0u, 23};', text)
        self.assertIn('kParse_82000200{0x82BA44C8, false, 3, -1, -1, -1, 10u, 0u, 23};', text)
        self.assertIn('ANY360_XDK_BIND_WITH(82000200, CrtParseNative, &kParse_82000200)', text)
        self.assertIn('ANY360_XDK_BIND(82000000, CrtFloorNative)  // floor',
                      xdk_crt.render([(0x82000000, 'floor', {})]))
        self.assertIn('None in this title.', xdk_crt.render([]))

    def test_main_except(self):
        self.write([(ISDIGIT, ISDIGIT_ASM), (ISSPACE, ISSPACE_ASM)])
        out, report = self.dir / 'out' / 'crt.cpp', self.dir / 'out' / 'crt.json'
        original = xdk_crt.load_signatures
        xdk_crt.load_signatures = signatures
        try:
            code = xdk_crt.main(['--generated', str(self.dir), '--out', str(out), '--json', str(report),
                                 '--except', '82000140'])
        finally:
            xdk_crt.load_signatures = original
        self.assertEqual(code, 0)
        self.assertIn('82000100', out.read_text())
        self.assertNotIn('82000140', out.read_text())
        self.assertEqual([e['address'] for e in json.loads(report.read_text())], ['0x82000100'])

    def test_main_module(self):
        # A guest DLL module's generated code: the same bindings as an executable's, without the D3D GPU wait step.
        step = forms.address('pause-ctr+priority')
        self.write([(ISDIGIT, ISDIGIT_ASM), (step, forms.body('pause-ctr+priority')),
                    (0x82F00000, forms.caller(0x82F00000, step, 0))])
        original = xdk_crt.load_signatures
        xdk_crt.load_signatures = signatures
        texts = {}
        try:
            for name, extra in (('exe', []), ('module', ['--module'])):
                out = self.dir / 'out' / (name + '.cpp')
                self.assertEqual(xdk_crt.main(['--generated', str(self.dir), '--out', str(out)] + extra), 0)
                texts[name] = out.read_text()
        finally:
            xdk_crt.load_signatures = original
        binds = {k: [line for line in v.splitlines() if line.startswith('ANY360_XDK_BIND')] for k, v in texts.items()}
        wait = 'ANY360_XDK_BIND(%08X, D3dGpuWaitStep)  // d3d_wait_step' % step
        self.assertIn(wait, binds['exe'])
        self.assertEqual(binds['module'], [line for line in binds['exe'] if line != wait])
        self.assertEqual(len(binds['module']), 1)

    def test_left_to_the_title(self):
        # What the title's own sources bind is left out with one line each; --except leaves out without a line.
        self.write([(ISDIGIT, ISDIGIT_ASM), (ISSPACE, ISSPACE_ASM)])
        out = self.dir / 'out.cpp'
        line = 'xdk_crt: ctype 0x%08X left to the title: its own sources bind it' % ISDIGIT
        with mock.patch.object(xdk_crt, 'load_signatures', signatures):
            for extra, logged in ((forms.own_sources(self, 'REX_FUNC(sub_%08X) {\n}\n' % ISDIGIT), 1),
                                  (['--except', '%08X' % ISDIGIT], 0)):
                code, lines = forms.printed(xdk_crt.main, ['--generated', str(self.dir), '--out', str(out)] + extra)
                self.assertEqual(code, 0)
                self.assertNotIn('(%08X' % ISDIGIT, out.read_text())
                self.assertIn('(%08X' % ISSPACE, out.read_text())
                self.assertEqual(lines.count(line), logged)

    def test_missing_bound_by_the_title(self):
        # A function of db/xdk.json no known build matches is NOT BOUND, unless the title's own sources bind it.
        self.write([(ISDIGIT, ISDIGIT_ASM), (NOT_CTYPE, NOT_CTYPE_ASM)])
        database = self.dir / 'xdk.json'
        database.write_text(json.dumps([
            {'name': 'isdigit', 'any360': 'native', 'note': 'bound by tools/xdk_crt.py', 'titles': {'one': '0x%08X' % ISDIGIT}},
            {'name': 'floor', 'any360': 'native', 'note': 'bound by tools/xdk_crt.py', 'titles': {'one': '0x%08X' % NOT_CTYPE}}]))
        left = 'xdk_crt: floor 0x%08X left to the title: its own sources bind it' % NOT_CTYPE
        with mock.patch.object(xdk_crt, 'load_signatures', signatures), mock.patch.object(xdk_crt, 'DATABASE', database):
            for name, extra, logged, reported in (
                    ('nobody', [], 0, True),
                    ('another address', forms.own_sources(self, 'ANY360_XDK_BIND(%08X, CrtFloorNative)\n' % OTHER), 0, True),
                    ('the title', forms.own_sources(self, 'ANY360_XDK_BIND(%08X, CrtFloorNative)\n' % NOT_CTYPE), 1, False),
                    ('--except', ['--except', '%08X' % NOT_CTYPE], 0, False)):
                with self.subTest(name):
                    errors = io.StringIO()
                    with contextlib.redirect_stderr(errors):
                        code, lines = forms.printed(xdk_crt.main, ['--generated', str(self.dir)] + extra)
                    self.assertEqual(code, 0)
                    self.assertEqual(lines.count(left), logged)
                    self.assertEqual('NOT BOUND' in errors.getvalue(), reported)

    def test_plain_kinds_bound_by_handler(self):
        body = ['addi r9,r3,-1', 'lbzu r6,1(r4)', 'ori r6,r6,32', 'stbu r6,1(r9)', 'b 0x82000904', 'blr']
        sig = {'functions': [{'kind': kind, 'sha256': xdk_crt.digest(xdk_crt.normalize(0x82000900 + 0x100 * i,
                                                                                         [[x, None] for x in body]))}
                             for i, kind in enumerate(['_stricmp'])],
               'character_class': []}
        self.write([(0x82000900, body), (0x82000A00, ['li r3,0', 'blr'])])
        found = xdk_crt.recognise(str(self.dir), sig)
        self.assertEqual([(a, k) for a, k, _ in found], [(0x82000900, '_stricmp')])
        self.assertIn('ANY360_XDK_BIND(82000900, CrtStricmp)  // _stricmp', xdk_crt.render(found))

    def test_d3d_wait_step(self):
        # The GPU wait step of two runtimes with a wait looping on it (Mirror's Edge's step, which pauses; Need for
        # Speed: Most Wanted's 2005 step, whose caller pauses): bound. The 2005 step with a caller that does not pause,
        # or a lock's spin: nothing bound (tools/xdk_d3d_wait.py's forms, never a guess).
        for name, pauses, bound in (('pause-ctr+priority', 0, True), ('caller-pause', 100, True),
                                    ('caller-pause', 0, False), ('not-lock-spin', 0, False)):
            with self.subTest(name, pauses=pauses):
                step = forms.address(name)
                self.write([(step, forms.body(name)), (0x82F00000, forms.caller(0x82F00000, step, pauses))])
                found = xdk_crt.recognise(str(self.dir), {'functions': [], 'character_class': []})
                self.assertEqual([(a, k) for a, k, _ in found], [(step, 'd3d_wait_step')] if bound else [])
                if bound:
                    self.assertIn('ANY360_XDK_BIND(%08X, D3dGpuWaitStep)  // d3d_wait_step' % step, xdk_crt.render(found))

    def test_bound_in_title_sources(self):
        # A function the title binds itself (its own macro, a hook, the weak symbol defined) is left out of the file;
        # the generated folder in the list is not read.
        gen = self.dir / 'generated'
        gen.mkdir()
        (gen / 'title_recomp.0.cpp').write_text('ANY360_XDK_BIND(82000E00, Nothing)\n')
        src = self.dir / 'src'
        src.mkdir()
        (src / 'natives.cpp').write_text('ANY360_XDK_BIND(82000A00, D3dGpuWaitStep)\nTITLE_BIND(0x82000B00, Poll)\n'
                                         'TITLE_BIND_D3D(82000F00, TextureOrOriginal)\n')
        (src / 'hooks.cpp').write_text('REX_HOOK_RAW(sub_82000C00)\nextern "C" void sub_82000D00(PPCContext& ctx, uint8_t* base) {}\n')
        (self.dir / 'list.txt').write_text('src/natives.cpp\nsrc/hooks.cpp\ngenerated/title_recomp.0.cpp\nsrc/missing.cpp\n')
        self.assertEqual(xdk_crt.bound_in(self.dir / 'list.txt', self.dir, gen),
                         {0x82000A00, 0x82000B00, 0x82000C00, 0x82000D00, 0x82000F00})

    def bound_by(self, source):
        (self.dir / 'own.cpp').write_text(source)
        (self.dir / 'own.txt').write_text('own.cpp\n')
        return xdk_crt.bound_in(self.dir / 'own.txt', self.dir, self.dir / 'generated')

    def test_bound_by_definition(self):
        # Each macro that defines a function in generated code also binds it when a title's source uses it.
        self.assertEqual(set(xdk_crt.DEFINITION_MACROS), {'DEFINE_REX_FUNC', 'PPC_FUNC_IMPL', 'REX_FUNC'})
        for macro in xdk_crt.DEFINITION_MACROS:
            for form in ('%s(sub_82452018) {\n}\n', '%s(__imp__sub_82452018) {\n}\n', 'extern "C" %s(sub_82452018)\n{\n}\n',
                         '%s( sub_82452018 ) /* the wait step */ { Wait(ctx, base); }\n',
                         'const char* kUrl = "http://any360";  %s(sub_82452018) {\n}\n',
                         "const char kQuote = '\"';  // \"\n%s(sub_82452018) {\n}\n"):
                with self.subTest(form=form % macro):
                    self.assertEqual(self.bound_by(form % macro), {0x82452018})
                    self.assertEqual(self.bound_by((form % macro).replace('\n', '\r\n')), {0x82452018})
            self.assertTrue(xdk_crt.DEFINE.match('%s(sub_82452018) {' % macro))

    def test_not_bound_without_definition(self):
        # A comment, a declaration and a call bind nothing, whatever definition stands next to them.
        for macro in xdk_crt.DEFINITION_MACROS:
            for text in ('// %s(sub_82452018) {\n', '/* the original:\n%s(sub_82452018) {\n}\n*/\n',
                         'int x;  // %s(sub_82452018) {\n',
                         '%s(sub_82452018);\n', 'extern "C" %s(sub_82452018);\n', '%s(sub_82452018);\nstruct Next {\n};\n',
                         'extern "C" %s(__imp__sub_82452018);\n'):
                with self.subTest(text=text % macro):
                    self.assertEqual(self.bound_by(text % macro), set())
                    self.assertEqual(self.bound_by(text % macro + '%s(sub_82000A00) {\n}\n' % macro), {0x82000A00})
            call = '%s(sub_82000A00) {\n  sub_82452018(ctx, base);\n  if (ctx.r3.u32) { __imp__sub_82452018(ctx, base); }\n}\n'
            self.assertEqual(self.bound_by(call % macro), {0x82000A00})
        self.assertEqual(self.bound_by('REX_EXTERN(sub_82452018);\nREX_EXTERN(__imp__sub_82452018);\n'), set())

    def test_table_kinds(self):
        # exp's head (Mirror's Edge's build): the table is what r11 holds at its first load, not after later adds.
        body = ['lis r11,-31993', 'addi r11,r11,1864', 'lfd f0,32(r11)', 'fmul f5,f0,f1', 'addi r11,r11,16',
                'lfd f13,0(r11)', 'fctiwz f4,f5', 'blr']
        sig = {'functions': [{'kind': 'exp', 'sha256': xdk_crt.digest(xdk_crt.normalize(0x82000900,
                                                                                      [[x, None] for x in body]))}],
               'character_class': []}
        self.write([(0x82000900, body)])
        found = xdk_crt.recognise(str(self.dir), sig)
        self.assertEqual(found, [(0x82000900, 'exp', {'table': 0x83070748})])
        text = xdk_crt.render(found)
        self.assertIn('static const ::any360::xdk::CrtExpBuild kTable_82000900{0x83070748};  // exp', text)
        self.assertIn('ANY360_XDK_BIND_WITH(82000900, CrtExpNative, &kTable_82000900)', text)
        with self.assertRaises(xdk_crt.Unrecognised):
            xdk_crt.table_base([['lis r10,-31993', None], ['lfd f0,0(r10)', None]])

    def test_pow_build(self):
        # pow's pool constants in the order of their first loads (Fable II's head), the table its first lis / addi;
        # a load repeated or through a register an addi moved is not a new constant. Bound with the log it calls (a
        # known build, its constants named by their order of loads); a pow whose log is not known is not bound.
        pool = [(-32256, 3376), (-32256, 3248), (-31953, -3216), (-31953, -3208), (-32256, 3240), (-31953, -5088),
                (-32256, 3536), (-32256, 3520), (-32256, 3552), (-32256, 3544)]
        body = ['fmr f31,f1']
        for i, (hi, lo) in enumerate(pool):
            body += ['lis r%d,%d' % (10 + i % 2, hi), 'lfd f0,%d(r%d)' % (lo, 10 + i % 2)]
            if i == 6:
                body += ['lis r31,-32255', 'addi r31,r31,3360', 'lfd f12,72(r31)', 'lfd f0,%d(r%d)' % (lo, 10 + i % 2)]
        body += ['bl 0x82000a00', 'blr']
        log = ['stfd f1,16(r1)', 'lis r11,-32255', 'addi r11,r11,3736', 'lfd f13,0(r11)', 'lfd f12,8(r11)',
               'lfd f11,40(r11)', 'lfd f10,64(r11)', 'lis r10,-32256']
        log += ['lfd f%d,%d(r10)' % (i, at) for i, at in enumerate((3704, 3696, 3672, 3688, 3640))]
        log += ['lis r11,-32255', 'lfd f0,3816(r11)', 'addi r11,r3,1', 'lfd f9,0(r11)', 'lfd f0,3632(r10)', 'lfd f0,3368(r10)', 'blr']
        roles = ['sqrt_half', 'ln2_hi', 'p0', 'q0', 'q1', 'p1', 'ln2_lo', 'q2', 'p2', 'two53', 'min', 'half']
        digest = lambda a, b: xdk_crt.digest(xdk_crt.normalize(a, [[x, None] for x in b]))
        sig = {'functions': [{'kind': 'pow', 'sha256': digest(0x82000900, body)},
                             {'kind': 'pow_log', 'sha256': digest(0x82000A00, log), 'roles': roles}],
               'character_class': []}
        self.write([(0x82000900, body), (0x82000A00, log)])
        found = xdk_crt.recognise(str(self.dir), sig)
        self.assertEqual(found, [(0x82000900, 'pow', {
            'table': 0x82010D20, 'zero': 0x82000D30, 'one': 0x82000CB0, 'huge': 0x832EF370, 'nan': 0x832EF378,
            'minus_one': 0x82000CA8, 'y_limit': 0x832EEC20, 'integer_limit': 0x82000DD0, 'sixteenth': 0x82000DC0,
            'two': 0x82000DE0, 'sixteen': 0x82000DD8, 'log': {
                'sqrt_half': 0x82010E98, 'ln2_hi': 0x82010EA0, 'p0': 0x82010EC0, 'q0': 0x82010ED8, 'q1': 0x82000E78,
                'p1': 0x82000E70, 'ln2_lo': 0x82000E58, 'q2': 0x82000E68, 'p2': 0x82000E38, 'two53': 0x82010EE8,
                'min': 0x82000E30, 'half': 0x82000D28}})])
        text = xdk_crt.render(found)
        self.assertIn('static const ::any360::xdk::CrtPowBuild kPow_82000900{0x82010D20, 0x82000D30, 0x82000CB0, '
                      '0x82000CA8, 0, 0x82000DC0, 0x82000DE0, 0x82000DD8, 0x832EEC20, 0x832EF370, 0x832EF378, '
                      '0x82000DD0, {0x82010E98, 0x82010EA0, 0x82010EC0, 0x82010ED8, 0x82000E78, 0x82000E70, '
                      '0x82000E58, 0x82000E68, 0x82000E38, 0x82010EE8, 0x82000E30, 0x82000D28}};', text)
        self.assertIn('ANY360_XDK_BIND_WITH(82000900, CrtPowNative, &kPow_82000900)', text)
        with self.assertRaises(xdk_crt.Unrecognised):
            xdk_crt.pow_build([['lis r10,-32768', None], ['lfd f0,3376(r10)', None]])
        self.write([(0x82000900, body)])
        self.assertEqual(xdk_crt.recognise(str(self.dir), sig), [])

    def test_merged_build(self):
        # A known build the recompiler merged with the code after it (Test Drive Unlimited's and Black Ops' asin / acos
        # cores, a vector register save helper after them): bound as the build when its instructions are closed on
        # themselves; not when a branch of theirs reaches the code after them or the last one falls through.
        core = ['fabs f13,f1', 'lis r11,-32070', 'addi r11,r11,26480', 'lfs f0,12(r11)', 'fcmpu cr6,f13,f0',
                'ble cr6,0x82000918', 'fsqrt f1,f13', 'blr']
        helper = ['li r11,-816', 'stvx128 v77,r11,r12', 'li r11,-800', 'stvx128 v78,r11,r12', 'blr']
        sig = {'functions': [{'kind': 'asin_acos', 'length': len(core),
                              'sha256': xdk_crt.digest(xdk_crt.normalize(0x82000900, [[x, None] for x in core]))}],
               'character_class': []}
        leaving = [('ble cr6,0x82000a24' if x.startswith('ble') else x) for x in core]
        self.write([(0x82000900, core + helper), (0x82000A00, leaving + helper)])
        found = xdk_crt.recognise(str(self.dir), sig)
        self.assertEqual(found, [(0x82000900, 'asin_acos', {'table': 0x82BA6770})])
        falling = [[x, None] for x in core[:-1] + ['fneg f1,f1'] + helper]
        self.assertIsNone(xdk_crt.closed_prefix(0x82000B00, falling, xdk_crt.normalize(0x82000B00, falling), len(core)))
        merged = [[x, None] for x in core + helper]
        self.assertEqual(xdk_crt.closed_prefix(0x82000900, merged, xdk_crt.normalize(0x82000900, merged), len(core)),
                         xdk_crt.normalize(0x82000900, [[x, None] for x in core]))

    def test_handlers_exist(self):
        natives = (pathlib.Path(__file__).resolve().parent.parent / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' /
                   'host' / 'xdk_natives.h').read_text(encoding='utf-8')
        for handler in list(xdk_crt.HANDLERS.values()) + [h for h, _ in xdk_crt.TABLES.values()] + ['CrtPowNative']:
            self.assertTrue('void %s(PPCContext& ctx' % handler in natives or '(%s,' % handler in natives, handler)

    def test_signatures_file(self):
        sig = xdk_crt.load_signatures()
        kinds = set(xdk_crt.HANDLERS) | set(xdk_crt.TABLES) | {'strtol', '_strtoi64', 'pow', 'pow_log'}
        hashes = [s['sha256'] for s in sig['functions'] + sig['character_class']]
        self.assertEqual(len(hashes), len(set(hashes)))
        for s in sig['functions']:
            self.assertIn(s['kind'], kinds)
            self.assertEqual(len(s['sha256']), 64)
            if s['kind'] in ('strtol', '_strtoi64'):
                self.assertEqual(len(s['registers']), 4)


if __name__ == '__main__':
    unittest.main()
