"""XAPI's functions over one kernel call found in generated code (tools/xapi_kernel.py), on sources written here: the
callee and the import by their names, a function that only branches to another, another import, a call too deep, a branch
out of the function, the shapes' names."""

import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xapi_kernel as xk  # noqa: E402


def function(address, asm):
    lines = ['DEFINE_REX_FUNC(sub_%08X) {' % address, '\tREX_FUNC_PROLOGUE();']
    for ins, call in asm:
        lines.append('\t// ' + ins)
        lines.append('\t%s(ctx, base);' % call if call else '\tctx.r0.u64 = 0;')
    return '\n'.join(lines + ['}', ''])


def wrapper(at, kernel, error, skip=5):
    return function(at, [('mflr r12', None), ('stw r12,-8(r1)', None), ('stwu r1,-96(r1)', None), ('li r4,0', None),
                         ('bl 0x82f00000', '__imp__' + kernel), ('cmpwi r3,0', None), ('blt 0x%08x' % (at + 4 * 9), None),
                         ('li r3,1', None), ('b 0x%08x' % (at + 4 * (6 + skip)), None),
                         ('bl 0x%08x' % error, 'sub_%08X' % error), ('li r3,0', None), ('addi r1,r1,96', None),
                         ('lwz r12,-8(r1)', None), ('mtlr r12', None), ('blr', None)])


def set_error(at):
    return function(at, [('mflr r12', None), ('stw r12,-8(r1)', None), ('stwu r1,-96(r1)', None),
                         ('bl 0x82f00010', '__imp__RtlNtStatusToDosError'), ('lwz r11,336(r13)', None),
                         ('cmplwi cr6,r11,0', None), ('bne cr6,0x%08x' % (at + 36), None), ('lwz r11,256(r13)', None),
                         ('stw r3,352(r11)', None), ('addi r1,r1,96', None), ('lwz r12,-8(r1)', None), ('mtlr r12', None),
                         ('blr', None)])


def title(shift=0):
    a = 0x82000000 + shift
    return {'%08X' % at: text for at, text in (
        (a, wrapper(a, 'NtSetEvent', a + 0x100)), (a + 0x100, set_error(a + 0x100)),
        (a + 0x200, function(a + 0x200, [('b 0x%08x' % (a + 0x100), 'sub_%08X' % (a + 0x100))])),
        (a + 0x300, wrapper(a + 0x300, 'NtReleaseMutant', a + 0x200)))}


class Kernel(unittest.TestCase):
    def test_found(self):
        self.assertEqual(xk.find(title()), [(0x82000000, 'SetEvent'), (0x82000100, 'SetLastNtError'),
                                            (0x82000200, 'SetLastNtError'), (0x82000300, 'ReleaseMutex')])

    def test_another_place_is_the_same(self):
        self.assertEqual([n for _, n in xk.find(title(0x123400))],
                         ['SetEvent', 'SetLastNtError', 'SetLastNtError', 'ReleaseMutex'])

    def test_another_import_branch_or_callee_is_not(self):
        for old, new in (('NtSetEvent', 'NtSetTimerEx'), ('cmpwi r3,0', 'cmpwi r3,1'), ('// li r4,0', '// li r4,1')):
            functions = title()
            functions['82000000'] = functions['82000000'].replace(old, new)
            self.assertNotIn(0x82000000, [a for a, _ in xk.find(functions)], new)
        functions = title()
        functions['82000100'] = functions['82000100'].replace('352(r11)', '348(r11)')
        self.assertEqual(xk.find(functions), [])

    def test_refused(self):
        functions = title()
        self.assertIsNone(xk.shape(functions, '82000400'))
        functions['82000000'] = functions['82000000'].replace('blt 0x82000024', 'blt 0x82000424')
        self.assertIsNone(xk.shape(functions, '82000000'))
        functions['82000200'] = functions['82000200'].replace('82000100', '82000200')
        self.assertIsNone(xk.shape(functions, '82000200'))

    def test_names(self):
        self.assertEqual(set(xk.SHAPES.values()), set(xk.NAMES))


if __name__ == '__main__':
    unittest.main()
