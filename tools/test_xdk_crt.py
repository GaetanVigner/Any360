"""The C runtime functions found in generated code (tools/xdk_crt.py), on generated sources written here: character
class functions of both mask shapes, a strtol core with its locale word and saved registers, entries resolved
through chains of moves to the core, the entries refused, the bindings written, --except, and the signatures file."""

import json
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xdk_crt  # noqa: E402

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
        # Two builds of the XDK D3D runtime's GPU wait step (Mirror's Edge's: priority lowered, counter in ctr, time-out
        # 5000; Crackdown's: counter on the stack, other device offsets, another flag bit), and near misses refused.
        delay = ['db16cyc'] * 8
        me = (['mflr r12', 'stwu r1,-112(r1)', 'mr r31,r3', 'li r11,4', 'lwz r29,0(r31)', 'cctpl'] + delay +
              ['addic. r11,r11,-1', 'bne 0x82000a1c', 'cctpm', 'lbz r11,10941(r29)', 'rlwinm. r11,r11,0,30,30',
               'bne 0x82000ac0', 'lwz r11,10896(r29)', 'lwz r10,256(r13)', 'lwz r30,88(r10)', 'stw r30,12(r31)',
               'lwz r11,12(r31)', 'subf r11,r11,r30', 'cmplwi cr6,r11,5000', 'bge cr6,0x82000ab0', 'li r3,1', 'blr'])
        cd = (['mflr r12', 'stwu r1,-128(r1)', 'mr r31,r3', 'li r11,4', 'lwz r29,0(r31)', 'stw r11,80(r1)'] + delay +
              ['lwz r11,80(r1)', 'addi r11,r11,-1', 'stw r11,80(r1)', 'cmplwi cr6,r11,0', 'bne cr6,0x82000b18',
               'lbz r11,10813(r29)', 'rlwinm. r11,r11,0,29,29', 'bne 0x82000bc0', 'lwz r10,256(r13)',
               'lwz r11,10768(r29)', 'lwz r30,88(r10)', 'lwz r10,12(r31)', 'subf r10,r10,r30', 'lwz r11,-3720(r11)',
               'cmplw cr6,r10,r11', 'bge cr6,0x82000bb0', 'li r3,1', 'blr'])
        seven = [i for i in me if i != 'db16cyc'] + delay[:7]                  # not the eight-word delay
        no_limit = [i for i in me if not i.startswith('cmplwi cr6,r11,5000')]  # no time-out
        no_flag = [i for i in me if not i.startswith('rlwinm.')]               # no device flag bit
        self.write([(0x82000A00, me), (0x82000B00, cd), (0x82000C00, seven), (0x82000D00, no_limit),
                    (0x82000E00, no_flag)])
        found = xdk_crt.recognise(str(self.dir), {'functions': [], 'character_class': []})
        self.assertEqual([(a, k) for a, k, _ in found], [(0x82000A00, 'd3d_wait_step'), (0x82000B00, 'd3d_wait_step')])
        self.assertIn('ANY360_XDK_BIND(82000A00, D3dGpuWaitStep)  // d3d_wait_step', xdk_crt.render(found))

    def test_bound_in_title_sources(self):
        # A function the title binds itself (its own macro, a hook, the weak symbol defined) is left out of the file;
        # the generated folder in the list is not read.
        gen = self.dir / 'generated'
        gen.mkdir()
        (gen / 'title_recomp.0.cpp').write_text('ANY360_XDK_BIND(82000E00, Nothing)\n')
        src = self.dir / 'src'
        src.mkdir()
        (src / 'natives.cpp').write_text('ANY360_XDK_BIND(82000A00, D3dGpuWaitStep)\nTITLE_BIND(0x82000B00, Poll)\n')
        (src / 'hooks.cpp').write_text('REX_HOOK_RAW(sub_82000C00)\nextern "C" void sub_82000D00(PPCContext& ctx, uint8_t* base) {}\n')
        (self.dir / 'list.txt').write_text('src/natives.cpp\nsrc/hooks.cpp\ngenerated/title_recomp.0.cpp\nsrc/missing.cpp\n')
        self.assertEqual(xdk_crt.bound_in(self.dir / 'list.txt', self.dir, gen),
                         {0x82000A00, 0x82000B00, 0x82000C00, 0x82000D00})

    def test_handlers_exist(self):
        natives = (pathlib.Path(__file__).resolve().parent.parent / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' /
                   'host' / 'xdk_natives.h').read_text(encoding='utf-8')
        for handler in xdk_crt.HANDLERS.values():
            self.assertTrue('void %s(PPCContext& ctx' % handler in natives or '(%s,' % handler in natives, handler)

    def test_signatures_file(self):
        sig = xdk_crt.load_signatures()
        kinds = set(xdk_crt.HANDLERS) | {'strtol', '_strtoi64'}
        hashes = [s['sha256'] for s in sig['functions'] + sig['character_class']]
        self.assertEqual(len(hashes), len(set(hashes)))
        for s in sig['functions']:
            self.assertIn(s['kind'], kinds)
            self.assertEqual(len(s['sha256']), 64)
            if s['kind'] in ('strtol', '_strtoi64'):
                self.assertEqual(len(s['registers']), 4)


if __name__ == '__main__':
    unittest.main()
