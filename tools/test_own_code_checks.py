"""The rows of a title's own-code check (tools/own_code_checks.py): a port's bind lines and their parameters, the
functions with no row and why, the branches counted and the reasons of those never taken, a function that cannot be a
model left out alone; then, where NFS Most Wanted's generated code is, its addresses. With --titles, each title's rows
hold every function its xdk_crt_limit_bench models (minutes)."""

import json
import pathlib
import sys
import tempfile
from pathlib import Path
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import own_code_checks as checks  # noqa: E402
import r3_reading  # noqa: E402
import xdk_crt  # noqa: E402

PORT = '''
#define PORT_BIND(address, handler) ANY360_XDK_BIND(address, handler)
constexpr uint32_t kStep = 0x82001000;
static constexpr ::any360::xdk::CrtTrigBuild kTrig{0x82002000, 0x82002100, 0x82002200};
static const ::any360::host::rexglue::xdk::CrtParseBuild kParse{kStep, false, 3, -1, -1, -1, 10u, 0u, 23};
ANY360_XDK_BIND(82000100, CrtTolower)
// ANY360_XDK_BIND(82000104, CrtToupper)
ANY360_XDK_BIND_WITH(82000108, XMemSet, kStep)
ANY360_XDK_BIND_WITH(8200010C, CrtSin, kTrig)
ANY360_XDK_BIND_WITH(82000110, CrtParseNative, &kParse)
ANY360_XDK_BIND_WITH(82000114, CrtAsin, ::any360::xdk::CrtAsinBuild{0x82A96AB0})
ANY360_XDK_BIND_WITH(82000118, XAudioFill, 512)
ANY360_XDK_BIND_WITH(8200011C, CrtAtan2, kNowhere)
ANY360_XDK_BIND(82000120, XAudioMixRamp)
ANY360_XDK_BIND(82000124, D3dState<::any360::host::rexglue::xdk::d3d_state::BlendFactor>)
#define KIND(name) D3dState<::any360::host::rexglue::xdk::d3d_state::name>
ANY360_XDK_BIND(82000134, KIND(FormatBlock))
ANY360_XDK_BIND(82000138, D3dState<xs::FormatBlock>)
ANY360_XDK_BIND(8200013C, KIND(BlendEnable))
ANY360_XDK_BIND(82000128, D3dState<::any360::host::rexglue::xdk::d3d_state::FlushCpuRange>)
ANY360_XDK_BIND_XAUDIO_MIX(8200012C, 0x82003000, 0x82003004, 1)
ANY360_XDK_BIND(82000130, CrtAtan2)
'''
MODEL = '''inline void sub_82000100(Ctx& ctx, const Memory& base) {
	// cmplwi cr6,r3,0
	ctx.cr6.compare<uint32_t>(ctx.r3.u32, 0, ctx.xer);
	// beq cr6,0x8200010c
	if (ctx.cr6.eq) goto loc_8200010C;
	// li r3,1
	ctx.r3.s64 = 1;
loc_8200010C:
	// blelr cr6
	if (!ctx.cr6.gt) return;
	// blr
	return;
}
'''


def numbers(rows):
    return {(a, h): p for a, h, p, _, _ in rows}


class Rows(unittest.TestCase):
    def inventory(self, port=PORT, picks=(), candidates=None):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            (root / 'src').mkdir()
            (root / 'src' / 'natives.cpp').write_text(port, encoding='utf-8')
            (root / 'titles' / 'some').mkdir(parents=True)
            if candidates:
                (root / 'titles' / 'some' / 'own_code.json').write_text(json.dumps({'candidates': candidates}), encoding='utf-8')
            with mock.patch.object(checks, 'ROOT', root), mock.patch.object(xdk_crt, 'recognise', return_value=list(picks)):
                return checks.inventory('some', {'port_src': [str(root / 'src')]}, ['generated'])

    def test_port_binds_with_their_own_parameters(self):
        rows, refused, others = self.inventory()
        self.assertEqual(numbers(rows), {
            (0x82000100, 'CrtTolower'): '', (0x82000108, 'XMemSet'): '0x82001000',
            (0x8200010C, 'CrtSin'): '{0x82002000, 0x82002100, 0x82002200}',
            (0x82000110, 'CrtParseNative'): '{0x82001000, false, 3, -1, -1, -1, 10u, 0u, 23}',
            (0x82000114, 'CrtAsin'): '{0x82A96AB0}', (0x82000118, 'XAudioFill'): '512',
            (0x82000128, 'FlushCpuRange'): '', (0x82000134, 'FormatBlock'): '', (0x82000138, 'FormatBlock'): ''})
        self.assertEqual(others, 2)
        self.assertEqual({a for a, _, _ in refused}, {0x8200011C, 0x82000120, 0x8200012C, 0x82000130})
        self.assertIn('kNowhere', next(why for a, _, why in refused if a == 0x8200011C))

    def test_the_same_address_twice_is_one_row_and_with_another_parameter_two(self):
        picks = [(0x82000100, 'ctype', {'locale': 0x82005000, 'mask': 4}), (0x82000200, 'memcpy', {})]
        rows, _, _ = self.inventory('ANY360_XDK_BIND(82000200, CrtMemcpy)\n', picks,
                                    {'0x82000300': ['XAudioFill', '256'], '0x82000304': ['XAudioFill', '']})
        self.assertEqual([r[:3] for r in rows], [(0x82000100, 'CrtCtypeNative', '{0x82005000u, 0x4u}'),
                                                 (0x82000200, 'CrtMemcpy', ''), (0x82000300, 'XAudioFill', '256')])
        rows, _, _ = self.inventory('ANY360_XDK_BIND_WITH(82000300, XAudioFill, 512)\n', (), {'0x82000300': ['XAudioFill', '256']})
        self.assertEqual(sorted(r[2] for r in rows), ['256', '512'])
        rows, _, _ = self.inventory('ANY360_XDK_BIND_WITH(82000300, XAudioFill, 256u)\n', (), {'0x82000300': ['XAudioFill', '256']})
        self.assertEqual(len(rows), 1)

    def test_every_handler_of_the_binder_has_inputs_or_says_what_tests_it(self):
        for handler in list(xdk_crt.HANDLERS.values()) + [t[0] for t in xdk_crt.TABLES.values()]:
            self.assertTrue(handler in checks.HANDLERS or handler in checks.ELSEWHERE, handler)
        source = (checks.ROOT / 'layer' / 'xdk' / 'tests' / 'xdk_own_code_tests.cpp').read_text(encoding='utf-8')
        for handler in checks.HANDLERS:
            self.assertRegex(source, r'(?:\nRow %s\(Model m|\(%s\)\n)' % (handler, handler))


    def test_addresses_other_programs_compare(self):
        burnout, svr = checks.other_programs('burnoutparadise'), checks.other_programs('svr2009')
        gta4 = checks.other_programs('gta4')
        self.assertEqual({gta4[0x829A4490], gta4[0x829A4440]}, {'host_xmem_context_tests_gta4'})
        self.assertNotIn(0x8218BF20, gta4)
        self.assertEqual(burnout[0x825E2290], 'xdk_xaudio_xma_builds_tests_burnoutparadise_825E2290')
        self.assertEqual(burnout[0x886B0530], 'xdk_xaudio_xma_builds_tests_burnoutparadise_886B0530')
        self.assertEqual(svr[0x8275DD78], 'xdk_xaudio_i3dl2_builds_tests_svr2009')
        self.assertNotIn(0x82CDB0D0, svr)


class Callers(unittest.TestCase):
    def callers(self, *after):
        lines = ['DEFINE_REX_FUNC(sub_82000100) {', '\t// bl 0x82000200'] + ['\t// ' + a for a in after] + ['}', '']
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'x_recomp.0.cpp').write_text('\n'.join(lines), encoding='utf-8')
            return checks.r3_callers(folder, [0x82000200])[0x82000200]

    def test_a_void_functions_r3(self):
        self.assertEqual(self.callers('lwz r11,456(r31)', 'mr r3,r31', 'blr '), 1)
        for read in ('mr r4,r3', 'stw r3,8(r1)', 'addi r3,r3,1', 'cmpwi cr6,r3,0', 'blr ', 'b 0x82000300'):
            self.assertEqual(self.callers('lwz r11,456(r31)', read, 'li r3,0'), 0, read)


class R3InF1(unittest.TestCase):
    """sub_82000200 has its result in f1; the others are what the title does after calling it."""
    CALL = ['mflr r12', 'bl 0x82000200']
    RETURN = ['addi r1,r1,96', 'blr ']

    def reading(self, functions, by_hand=()):
        lines = []
        for address, body in {0x82000200: ['fmul f1,f1,f2', 'blr '], **functions}.items():
            lines += ['DEFINE_REX_FUNC(sub_%08X) {' % address]
            for n, ins in enumerate(body):
                lines += ['loc_%08X:' % (address + 4 * n), '\t// ' + ins]
            lines += ['}', '']
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'x_recomp.0.cpp').write_text('\n'.join(lines), encoding='utf-8')
            return r3_reading.reading(folder, [0x82000200], by_hand)[0x82000200]

    def test_no_reader(self):
        sentence, stops = self.reading({0x82000300: self.CALL + ['li r3,4'] + self.RETURN})
        self.assertEqual(stops, [])
        self.assertIn('1 calls and 0 functions', sentence)

    def test_a_reader_after_the_call_in_a_callee_and_past_a_return(self):
        for functions in ({0x82000300: self.CALL + ['mr r4,r3'] + self.RETURN},
                          {0x82000300: self.CALL + ['beq cr6,0x82000314', 'li r3,0', 'blr ', 'stw r3,0(r4)', 'blr ']},
                          {0x82000300: self.CALL + ['bl 0x82000400', 'li r3,0'] + self.RETURN, 0x82000400: ['lwz r3,0(r3)', 'blr ']},
                          {0x82000300: self.CALL + self.RETURN, 0x82000400: ['bl 0x82000300', 'cmpwi cr6,r3,0', 'blr ']}):
            self.assertEqual(len(self.reading(functions)[1]), 1, functions)

    def test_what_is_not_followed_stops_it(self):
        for after in ('bctrl ', 'bctr ', 'bl 0x82000900'):
            self.assertEqual(len(self.reading({0x82000300: self.CALL + [after, 'li r3,0'] + self.RETURN})[1]), 1, after)

    def test_a_read_below_r1(self):
        for after, n in (('lwz r11,-16(r1)', 1), ('addi r11,r1,-16', 1), ('lwz r11,16(r1)', 0)):
            _, stops = self.reading({0x82000300: self.CALL + [after, 'li r3,0', 'addi r1,r1,96', 'lwz r12,-8(r1)', 'blr ']})
            self.assertEqual(len(stops), n, after)

    def test_a_function_called_through_a_pointer(self):
        sentence, stops = self.reading({0x82000300: self.CALL + self.RETURN})
        self.assertEqual(stops, [])
        self.assertIn('1 of those have no direct caller', sentence)
        some_value = {0x82000300: ['beq cr6,0x82000310', 'bl 0x82000200', 'addi r1,r1,96', 'blr ', 'li r3,1', 'blr ']}
        self.assertEqual(len(self.reading(some_value)[1]), 1)
        sentence, stops = self.reading(some_value, {0x82000300})
        self.assertEqual(stops, [])
        self.assertIn('1 by hand', sentence)


class ErrorReports(unittest.TestCase):
    def test_errno_and_invalid_parameter_by_their_instructions(self):
        def text(*body):
            return ''.join('\t// %s\n' % i for i in body)
        errno = ['mflr r12', 'stw r12,-8(r1)', 'stwu r1,-96(r1)', 'bl 0x82000900', 'cmplwi r3,0', 'bne 0x82000224',
                 'lis r11,-32119', 'addi r3,r11,11192', 'b 0x82000228', 'addi r3,r3,8', 'addi r1,r1,96', 'lwz r12,-8(r1)',
                 'mtlr r12', 'blr ']
        reported = ['bl 0x82000200', 'li r11,22', 'li r7,0', 'stw r11,0(r3)', 'li r6,0', 'li r5,0', 'li r4,0', 'li r3,0',
                    'bl 0x82000300']
        functions = {'82000100': text(*reported) + '\tsub_82000200(ctx, base);\n\tsub_82000300(ctx, base);\n',
                     '82000200': text(*errno), '82000300': text('blr ')}
        self.assertEqual(checks.find_stubs(functions, ['82000100'], {}), {'82000200': '_errno', '82000300': '_invalid_parameter'})
        functions['82000200'] = functions['82000200'].replace('addi r3,r3,8', 'addi r3,r3,12')
        self.assertEqual(checks.find_stubs(functions, ['82000100'], {}), {})


class Branches(unittest.TestCase):
    def test_each_branch_is_counted_at_its_address(self):
        text, paths = checks.instrument(MODEL, 7, {})
        self.assertEqual([p[:3] for p in paths], [[0x82000100, 0x82000104, 'beq cr6,0x8200010c'],
                                                  [0x82000100, 0x8200010C, 'blelr cr6']])
        self.assertIn('if (::own_code::Took(7, (ctx.cr6.eq))) goto loc_8200010C;', text)
        self.assertIn('if (::own_code::Took(8, (!ctx.cr6.gt))) return;', text)

    def test_a_reason_follows_the_instructions_not_the_address(self):
        body = [['cmplwi cr6,r3,0', None], ['beq cr6,0x8200010c', None], ['li r3,1', None], ['blelr cr6', None], ['blr', None]]
        digest = xdk_crt.digest(xdk_crt.normalize(0x82000100, body))
        reasons = {digest: {'branches': {'+0xC': {'not taken': 'never above'}}}}
        for text in (MODEL, MODEL.replace('820001', '820005')):
            _, paths = checks.instrument(text, 0, reasons)
            self.assertEqual([p[3:] for p in paths], [[None, None], ['never above', None]])

    def test_what_the_counters_do_not_know_is_refused(self):
        for line in ('\tswitch (ctx.r3.u32) {', '\tif (ctx.r3.u32) ctx.r4.u64 = 0;'):
            with self.assertRaises(checks.Refused):
                checks.instrument(MODEL.replace('\tctx.r3.s64 = 1;', line), 0, {})
        with self.assertRaises(checks.Refused):
            checks.instrument(MODEL.replace('loc_8200010C:', 'loc_82000110:'), 0, {})


class Image:
    def __init__(self, words):
        self.words = words

    def word(self, address):
        return self.words.get(address)


class Waits(unittest.TestCase):
    """The GPU wait step's words, read from the forms of tools/test_xdk_d3d_wait_forms.json."""

    def form(self, name, words):
        forms = json.loads((pathlib.Path(__file__).resolve().parent / 'test_xdk_d3d_wait_forms.json').read_text())
        return checks.wait_form(int(forms[name]['address'], 16), forms[name]['instructions'], [Image(words)])

    def test_a_step_with_a_debug_trap_and_a_global(self):
        self.assertEqual(self.form('caller-pause', {0x82A2D8E0: 0}),
                         '{10433u, 4u, 10384u, 10376u, 10488u, 8u, 4u, 2000u, 0x00000000u, false, 0x8262EA20u, '
                         '0x825A5680u, {13628u}, {0x82A2D8E0u}}')

    def test_a_time_out_in_the_image(self):
        self.assertEqual(self.form('pause-ctr+priority-word', {0x83E2F178: 5000}),
                         '{11069u, 2u, 11024u, 11016u, 11148u, 8u, 12u, 0u, 0x83E2F178u, true, 0x8362B6A8u, '
                         '0x83672178u, {}, {}}')

    def test_what_cannot_be_read_is_refused(self):
        for name, words in (('caller-pause', {}), ('pause-ctr+priority-word', {}),
                            ('pause-ctr+priority-word', {0x83E2F178: 0}), ('not-lock-spin', {})):
            with self.subTest(name, words=words), self.assertRaises(checks.Refused):
                self.form(name, words)


class Reasons(unittest.TestCase):
    def test_file(self):
        for digest, entry in json.loads(checks.UNREACHED.read_text(encoding='utf-8')).items():
            self.assertRegex(digest, r'^[0-9a-f]{16,}$')
            self.assertTrue(entry['name'] and entry['branches'])
            for at, ways in entry['branches'].items():
                self.assertRegex(at, r'^\+0x[0-9A-F]+$')
                self.assertTrue(ways and set(ways) <= {'taken', 'not taken'} and all(ways.values()))


def built(title):
    with tempfile.TemporaryDirectory() as folder:
        checks.build(title, pathlib.Path(folder))
        text = (pathlib.Path(folder) / 'own_code_rows.h').read_text(encoding='utf-8')
    head = text.split('AddWrongAddresses')[0].split('AddRows')[1]
    return {int(a, 16) for a in checks.re.findall(r'push_back\(\w+\(\{0x([0-9A-F]{8})u', head)}


NFS = [0x828501F8, 0x828502F8, 0x82850588, 0x826BC0C0, 0x826BB468, 0x828502E0, 0x826BB0B0, 0x826C05F8, 0x826B9A70,
       0x826BD840, 0x826B9870, 0x8289DB70, 0x826B93B0, 0x826B93C0, 0x826B93D0, 0x826B93E0, 0x826B9400, 0x826C2E38,
       0x826C3130, 0x826C3150, 0x826C3170, 0x826C3190, 0x826C31B0, 0x826C3488, 0x826C34A8, 0x826C34C8, 0x826C34E8,
       0x82861488, 0x82861350, 0x828614F0, 0x82861420, 0x82861558, 0x828613B8, 0x828612E8, 0x8267BB08, 0x825A23A8,
       0x826BDFC0, 0x826BE420]


def present(title):
    return any(pathlib.Path(f).is_dir() for f in checks.listed(checks.config(title).get('generated')))


@unittest.skipUnless(present('nfsmw'), 'no generated code of NFS Most Wanted on this machine')
class Nfs(unittest.TestCase):
    def test_addresses(self):
        self.assertEqual(set(NFS) - built('nfsmw'), set())


@unittest.skipUnless('--titles' in sys.argv, 'with --titles')
class Titles(unittest.TestCase):
    def test_every_bench_function_has_a_row(self):
        for title in ['crackdown', *checks.bench.TITLE_FUNCTIONS]:
            if present(title):
                with self.subTest(title=title):
                    self.assertEqual({r[0] for r in checks.bench_rows(title, [])} - built(title), set())


if __name__ == '__main__':
    unittest.main(argv=[a for a in sys.argv if a != '--titles'])
