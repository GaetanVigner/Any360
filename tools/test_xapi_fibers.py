"""XAPI's fiber functions found in generated code (tools/xapi_fibers.py), on generated sources written here: both
SwitchToFiber variants, the bindings written, a title with no fibers, a VMX set with no layout, two candidates;
CreateFiber and ConvertThreadToFiber in both shapes read (their build: what they call, the tag, the start thunk), a
shape not read, one without the other, a fill that is not memset."""

import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xapi_fibers  # noqa: E402
from test_xdk_d3d_wait import own_sources, printed  # noqa: E402

KSP, CREATE_STACK, DELETE_STACK = 0x83000100, 0x83000110, 0x83000120
SAVE27, REST27, ALLOC, FREE, LAST_ERROR, MEMSET = 0x83000200, 0x83000250, 0x82000500, 0x82000540, 0x82000580, 0x82000A00


def function(address, asm):
    lines = ['DEFINE_REX_FUNC(sub_%08X) {' % address, '\tREX_FUNC_PROLOGUE();']
    for i in asm:
        lines.append('\t// ' + i)
        lines.append('\tctx.r0.u64 = 0;')
    return '\n'.join(lines + ['}', ''])


def switch(vmx):
    asm = list(xapi_fibers.SWITCH_PROLOGUE)
    asm += ['std r%d,%d(r5)' % (14 + i, 152 + 8 * i) for i in range(18)] + ['stw r6,296(r5)', 'stw r7,28(r5)']
    for n in vmx:
        asm.append('stvlxl128 v%d,r5,r11' % n if n >= 64 else 'stvxl v%d,r9,r11' % n)
    asm += ['ld r%d,%d(r3)' % (14 + i, 152 + 8 * i) for i in range(18)] + ['mtcr r6', 'mtlr r7']
    asm += xapi_fibers.SWITCH_EPILOGUE + ['b 0x%08x' % KSP]
    return asm


DELETE = ['mflr r12', 'lwz r11,256(r13)', 'mr r31,r3', 'lwz r11,356(r11)', 'cmplw cr6,r11,r31', 'bne cr6,0x82000040',
          'bl 0x82000300', 'li r3,1', 'bl 0x82000400', 'lwz r4,12(r31)', 'lwz r3,4(r31)', 'bl 0x%08x' % DELETE_STACK,
          'blr']
TO_THREAD = ['lwz r11,256(r13)', 'lwz r3,356(r11)', 'cmplwi cr6,r3,0', 'beq cr6,0x82000320', 'li r10,0',
             'stw r10,356(r11)', 'li r3,1', 'blr', 'li r3,1281', 'blr']


def instantiate(shape, address, calls, constants):
    """A shape of xapi_fibers back to instructions at `address`: X the next of `calls`, K the next of `constants`."""
    calls, constants, out = list(calls), list(constants), []
    for i in shape:
        if '@' in i:
            head, index = i.split('@')
            i = head + '0x%08x' % (address + 4 * int(index))
        elif i.endswith(' X'):
            i = i[:-1] + '0x%08x' % calls.pop(0)
        elif i.endswith(',K'):
            i = i[:-1] + str(constants.pop(0))
        out.append(i)
    assert not calls and not constants
    return out


CREATE_AT, TO_FIBER_AT = 0x82000400, 0x82000300 + 0x1000
TAG = 25731  # lis r4,25731: 0x64830000


def create(order=0, memset=MEMSET, alloc=ALLOC):
    return instantiate(xapi_fibers.CREATE_FIBER[order], CREATE_AT,
                       [SAVE27, alloc, LAST_ERROR, CREATE_STACK, FREE, memset, REST27],
                       [TAG, TAG, -31900, -12736])


TO_FIBER = instantiate(xapi_fibers.CONVERT_THREAD, TO_FIBER_AT, [LAST_ERROR, ALLOC], [TAG])
MEMSET_BODY = instantiate(xapi_fibers.MEMSET, MEMSET, [], [])


class XapiFibersTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, functions, imports=True):
        table = ['\t{ 0x%08X, __imp__KeSetCurrentStackPointers },' % KSP,
                 '\t{ 0x%08X, __imp__MmCreateKernelStack },' % CREATE_STACK,
                 '\t{ 0x%08X, __imp__MmDeleteKernelStack },' % DELETE_STACK,
                 '\t{ 0x%08X, __savegprlr_27 },' % SAVE27, '\t{ 0x%08X, __restgprlr_27 },' % REST27] if imports else []
        (self.dir / 'title_init.cpp').write_text('\n'.join(table) + '\n')
        (self.dir / 'title_recomp.0.cpp').write_text(''.join(function(a, asm) for a, asm in functions))

    def run_tool(self, *extra):
        out = self.dir / 'out' / 'fibers.cpp'
        code = xapi_fibers.main(['--generated', str(self.dir), '--out', str(out)] + list(extra))
        return code, out.read_text() if out.exists() else ''

    def family(self, vmx, create_body=None):
        return [(0x82000100, switch(vmx)), (0x82000200, DELETE), (0x82000300, TO_THREAD),
                (CREATE_AT, create() if create_body is None else create_body),
                (TO_FIBER_AT, TO_FIBER), (MEMSET, MEMSET_BODY),
                (0x82000600, ['mr r3,r31', 'bl 0x82000700', 'li r3,14', 'bl 0x82000800'] + switch(vmx))]

    def test_vmx64_variant(self):
        self.write(self.family(range(64, 128)))
        code, text = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('ANY360_XDK_BIND_WITH(82000100, XapiSwitchToFiber, &::any360::sys::kXapiFiberVmx64)', text)
        self.assertIn('ANY360_XDK_BIND(82000200, XapiDeleteFiber)', text)
        self.assertIn('ANY360_XDK_BIND(82000300, XapiConvertFiberToThread)', text)
        self.assertIn('fiber start thunk (CreateFiber\'s lr slot): 0x8363CE40', text)
        self.assertIn('ConvertThreadToFiber: 0x82001300', text)
        self.assertIn('extern "C" void sub_82000500(PPCContext& __restrict ctx, uint8_t* base);', text)
        self.assertIn('&sub_82000500, &sub_82000540, &sub_82000580, &__imp__MmCreateKernelStack, '
                      '&__imp__MmDeleteKernelStack,', text)
        self.assertIn('0x64830000u, 0x8363CE40u, 0x82000400u, 0x82001300u};', text)
        self.assertIn('ANY360_XDK_BIND_WITH(82000400, XapiCreateFiber, &kXapiFiberBuild)', text)
        self.assertIn('ANY360_XDK_BIND_WITH(82001300, XapiConvertThreadToFiber, &kXapiFiberBuild)', text)

    def test_left_to_the_title(self):
        # Each function the title's own sources define is left to them, one line each, the others bound as before; the
        # build the two creators share is written while one of them is still bound.
        names = {0x82000100: 'SwitchToFiber', 0x82000200: 'DeleteFiber', 0x82000300: 'ConvertFiberToThread',
                 CREATE_AT: 'CreateFiber', TO_FIBER_AT: 'ConvertThreadToFiber'}
        self.write(self.family(range(64, 128)))
        for own in [[a] for a in names] + [[CREATE_AT, TO_FIBER_AT], list(names)]:
            with self.subTest([names[a] for a in own]):
                source = ''.join('REX_FUNC(sub_%08X) {\n}\n' % a for a in own)
                (code, text), lines = printed(self.run_tool, *own_sources(self, source))
                self.assertEqual(code, 0)
                for address, name in names.items():
                    bound = any(line.startswith('ANY360_XDK_BIND') and '(%08X, Xapi%s' % (address, name) in line
                                for line in text.splitlines())
                    self.assertEqual(bound, address not in own)
                    self.assertEqual(lines.count('xapi_fibers: %s 0x%08X left to the title: its own sources bind it'
                                                 % (name, address)), int(address in own))
                    self.assertEqual('// %s 0x%08X: left to the title, whose own sources bind it.' % (name, address)
                                     in text.splitlines(), address in own)
                self.assertEqual('XapiFiberBuild kXapiFiberBuild{' in text, not {CREATE_AT, TO_FIBER_AT} <= set(own))

    def test_create_fiber_second_order(self):
        self.write(self.family(range(14, 32), create(order=1)))
        code, text = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('XapiCreateFiber, &kXapiFiberBuild', text)

    def test_create_fiber_refused(self):
        other = create()
        other[other.index('li r29,16384')] = 'li r29,8192'
        for body in (other, create(memset=0x82000A40), create(alloc=0x82000520)):
            self.write(self.family(range(14, 32), body))
            self.assertEqual(self.run_tool()[0], 1)
        self.write([f for f in self.family(range(14, 32)) if f[0] != TO_FIBER_AT])
        self.assertEqual(self.run_tool()[0], 1)

    def test_no_creation(self):
        self.write([f for f in self.family(range(14, 32)) if f[0] not in (TO_FIBER_AT, CREATE_AT)])
        code, text = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('XapiSwitchToFiber', text)
        self.assertNotIn('XapiCreateFiber', text)

    def test_vmx14_and_none_variants(self):
        self.write(self.family(range(14, 32)))
        self.assertIn('kXapiFiberVmx14', self.run_tool()[1])
        self.write(self.family([]))
        self.assertIn('&::any360::sys::kXapiFiber)', self.run_tool()[1])

    def test_no_fibers(self):
        self.write([(0x82000200, ['li r3,0', 'blr'])], imports=False)
        code, text = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('nothing bound', text)
        self.assertNotIn('ANY360_XDK_BIND', text.replace('ANY360_XDK_BIND is', ''))

    def test_unknown_vmx_set(self):
        self.write(self.family(range(64, 96)))
        self.assertEqual(self.run_tool()[0], 1)

    def test_two_candidates(self):
        self.write(self.family(range(64, 128)) + [(0x82000900, DELETE)])
        self.assertEqual(self.run_tool()[0], 1)

    def test_missing_delete(self):
        self.write([f for f in self.family(range(64, 128)) if f[0] != 0x82000200])
        self.assertEqual(self.run_tool()[0], 1)


if __name__ == '__main__':
    unittest.main()
