"""The D3D runtime's GPU wait step found in generated code (tools/xdk_d3d_wait.py), on generated sources written here
from the step's instructions in each XDK build seen (tools/test_xdk_d3d_wait_forms.json): every form recognised with
its offsets, each fixed point changed and no longer recognised, a lock's spin and a frame limiter left alone, the
callers looping on it, the binding written (executable and module), a title with none, two steps, --except."""

import contextlib
import io
import json
import pathlib
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xdk_d3d_wait  # noqa: E402

FORMS = json.loads((pathlib.Path(__file__).resolve().parent / 'test_xdk_d3d_wait_forms.json').read_text())


def body(name):
    return FORMS[name]['instructions']


def address(name):
    return int(FORMS[name]['address'], 16)


def function(at, asm):
    lines = ['DEFINE_REX_FUNC(sub_%08X) {' % at, '\tREX_FUNC_PROLOGUE();']
    for i in asm:
        lines.append('\t// ' + i)
        lines.append('\tctx.r0.u64 = 0;')
    return '\n'.join(lines + ['}', ''])


def caller(at, step, pauses=0):
    """A wait looping on the step: begin, step, look at the word, back to the step."""
    loop = at + 8
    asm = ['mflr r12', 'addi r3,r1,80', 'bl 0x%08x' % step, 'cmpwi r3,0', 'beq 0x%08x' % (at + 4 * (8 + pauses))]
    asm += ['db16cyc'] * pauses
    asm += ['lwz r11,0(r30)', 'cmplw cr6,r11,r29', 'bne cr6,0x%08x' % loop, 'blr']
    return asm


class FormsTests(unittest.TestCase):
    EXPECTED = {
        'pause-memory': ('pause-memory-5000ms', 10813, 4, 10768, 8, 12),
        'pause-memory-gta4': ('pause-memory-5000ms', 10941, 2, 10896, 8, 12),
        'pause-addic': ('pause-addic-5000ms-retry', 10941, 2, 10896, 8, 12),
        'pause-addic+priority': ('pause-addic+priority-5000ms-retry', 10941, 2, 10896, 8, 12),
        'pause-ctr+priority': ('pause-ctr+priority-5000ms-retry', 10941, 2, 10896, 8, 12),
        'pause-ctr+priority-word': ('pause-ctr+priority-word-retry', 11069, 2, 11024, 8, 12),
        'caller-pause': ('caller-pause-2000ms', 10433, 4, 10384, 8, 4),
    }

    def test_every_form(self):
        for name, want in self.EXPECTED.items():
            with self.subTest(name):
                f = xdk_d3d_wait.step_form(address(name), body(name))
                self.assertIsNotNone(f)
                got = (xdk_d3d_wait.variant(f), f['stop_flag'], f['stop_mask'], f['read_pointer'],
                       f['state_read_pointer'], f['state_time'])
                self.assertEqual(got, want)

    def test_not_waits(self):
        for name in ('not-lock-spin', 'not-frame-limiter', 'caller-pause-caller'):
            with self.subTest(name):
                self.assertIsNone(xdk_d3d_wait.step_form(address(name), body(name)))

    def test_masked_digest_ignores_addresses_and_offsets(self):
        a, b = body('pause-memory'), [re.sub(r'10813', '10941', i) for i in body('pause-memory')]
        self.assertEqual(xdk_d3d_wait.digest(xdk_d3d_wait.masked(0x826BBEE0, a)),
                         xdk_d3d_wait.digest(xdk_d3d_wait.masked(0x826BBEE0, b)))

    def changed(self, name, old, new, count=1):
        asm = list(body(name))
        hits = [k for k, i in enumerate(asm) if re.search(old, i)]
        self.assertTrue(hits, old)
        for k in hits[:count]:
            asm[k] = re.sub(old, new, asm[k])
        return xdk_d3d_wait.step_form(address(name), asm)

    def test_each_fixed_point_changed(self):
        cases = [
            ('device from the state', r'^lwz r29,0\(r31\)$', 'lwz r29,4(r31)'),
            ('stop flag byte', r'^lbz r11,10813\(r29\)$', 'lbz r11,10813(r30)'),
            ('stop flag test', r'^rlwinm\. r11,r11,0,29,29$', 'rlwinm. r11,r11,0,28,29'),
            ('thread block', r'^lwz r10,256\(r13\)$', 'lwz r10,252(r13)'),
            ('time from the thread', r'^lwz r30,88\(r10\)$', 'lwz r30,84(r10)'),
            ('read pointer through the device', r'^lwz r11,10768\(r29\)$', 'lwz r11,10768(r28)'),
            ('time-out', r',5000$', ',50'),
            ('return of 1', r'^li r3,1$', 'li r3,2'),
            ('return of 0', r'^li r3,0$', 'li r3,3'),
            ('pause count', r'^li r11,4$', 'li r11,5'),
            ('eight pauses', r'^db16cyc$', 'nop'),
        ]
        for what, old, new in cases:
            with self.subTest(what):
                self.assertIsNone(self.changed('pause-memory', old, new))

    def test_fixed_points_of_the_newer_forms(self):
        self.assertIsNone(self.changed('pause-ctr+priority', r'^bdnz ', 'bne '))
        self.assertIsNone(self.changed('pause-addic', r'^addic\. r11,r11,-1$', 'addic. r11,r11,-2'))
        self.assertIsNone(self.changed('caller-pause', r'^stw r11,8\(r30\)$', 'stw r11,8(r1)'))
        asm = list(body('pause-ctr+priority'))
        asm.insert(5, 'lwarx r10,0,r3')
        self.assertIsNone(xdk_d3d_wait.step_form(address('pause-ctr+priority'), asm))


def own_sources(case, text):
    """A title's own source holding `text`, outside its generated folder, as the binding tools' options name it."""
    folder = tempfile.TemporaryDirectory()
    case.addCleanup(folder.cleanup)
    (pathlib.Path(folder.name) / 'own.cpp').write_text(text)
    (pathlib.Path(folder.name) / 'list.txt').write_text('own.cpp\n')
    return ['--sources', str(pathlib.Path(folder.name) / 'list.txt'), '--source-dir', folder.name]


def printed(run, *args):
    """What `run` returns, and the lines it prints."""
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        result = run(*args)
    return result, out.getvalue().splitlines()


class ToolTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, functions):
        (self.dir / 'title_init.cpp').write_text('')
        (self.dir / 'title_recomp.0.cpp').write_text(''.join(function(a, asm) for a, asm in functions))

    def run_tool(self, *extra):
        out = self.dir / 'out' / 'wait.cpp'
        js = self.dir / 'out.json'
        code = xdk_d3d_wait.main(['--generated', str(self.dir), '--out', str(out), '--json', str(js)] + list(extra))
        return code, out.read_text() if out.exists() else '', json.loads(js.read_text()) if js.exists() else None

    def title(self, name='pause-ctr+priority', pauses=0):
        step = address(name)
        return [(0x82100000, caller(0x82100000, step, pauses)), (step, body(name)),
                (0x82100100, ['mflr r12', 'bl 0x%08x' % step, 'blr']), (0x82100200, body('not-lock-spin'))]

    def test_binding_written(self):
        self.write(self.title())
        code, text, report = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('#include "any360/host/xdk_natives.h"', text)
        self.assertIn('ANY360_XDK_BIND(824B3F38, D3dGpuWaitStep)', text)
        self.assertIn('Callers looping on it: 0x82100000.', text)
        self.assertIn('Callers calling it once: 0x82100100.', text)
        self.assertEqual(report['step']['variant'], 'pause-ctr+priority-5000ms-retry')
        self.assertEqual([c['address'] for c in report['callers'] if c['loop']], ['0x82100000'])

    def test_module_form(self):
        self.write(self.title())
        code, text, _ = self.run_tool('--module')
        self.assertEqual(code, 0)
        self.assertIn('#include "any360/host/module_imports.h"', text)
        self.assertIn('ANY360_MODULE_XDK_BIND(824B3F38, D3dGpuWaitStep)', text)
        self.assertNotIn('#include "any360/host/xdk_natives.h"', text)

    def test_except(self):
        self.write(self.title())
        code, text, _ = self.run_tool('--except', '824B3F38')
        self.assertEqual(code, 0)
        self.assertNotIn('ANY360_XDK_BIND', text)
        self.assertIn('Left out', text)

    def test_left_to_the_title(self):
        # A step the title's own sources bind or define: no binding, one line that says so. Its --except stands as before
        # with those sources given, and another function of theirs changes nothing.
        self.write(self.title())
        line = 'xdk_d3d_wait: the GPU wait step 0x824B3F38 left to the title: its own sources bind it'
        for own in ('REX_FUNC(sub_824B3F38) {\n}\n', 'ANY360_MODULE_XDK_BIND(824B3F38, D3dGpuWaitStep)\n'):
            (code, text, _), lines = printed(self.run_tool, '--module', *own_sources(self, own))
            self.assertEqual(code, 0)
            self.assertNotIn('ANY360_MODULE_XDK_BIND', text)
            self.assertIn('// Left to the title, whose own sources bind it.', text)
            self.assertEqual(lines.count(line), 1)
        other = own_sources(self, 'REX_FUNC(sub_82100200) {\n}\n')
        (code, text, _), lines = printed(self.run_tool, '--module', *other)
        self.assertEqual(code, 0)
        self.assertIn('ANY360_MODULE_XDK_BIND(824B3F38, D3dGpuWaitStep)', text)
        self.assertNotIn(line, lines)
        for extra in (other, own_sources(self, 'REX_FUNC(sub_824B3F38) {\n}\n')):
            (code, text, _), lines = printed(self.run_tool, '--module', '--except', '824B3F38', *extra)
            self.assertEqual(code, 0)
            self.assertNotIn('ANY360_MODULE_XDK_BIND', text)
            self.assertIn('Left out (--except)', text)
            self.assertNotIn(line, lines)
            self.assertTrue(lines[-1].endswith('(left out: --except)'))

    def test_caller_pause_form_needs_a_pausing_caller(self):
        self.write(self.title('caller-pause', pauses=100))
        code, text, _ = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn('ANY360_XDK_BIND(825A5B20, D3dGpuWaitStep)', text)
        self.write(self.title('caller-pause', pauses=0))
        code, _, _ = self.run_tool()
        self.assertEqual(code, 1)

    def test_no_looping_caller_stops(self):
        step = address('pause-memory')
        self.write([(step, body('pause-memory')), (0x82100100, ['mflr r12', 'bl 0x%08x' % step, 'blr'])])
        code, _, _ = self.run_tool()
        self.assertEqual(code, 1)

    def test_no_step(self):
        self.write([(0x82100200, body('not-lock-spin')), (0x82100000, body('not-frame-limiter'))])
        code, text, report = self.run_tool()
        self.assertEqual(code, 0)
        self.assertNotIn('ANY360_XDK_BIND', text)
        self.assertIn('nothing bound', text)
        self.assertIsNone(report['step'])

    def test_two_steps_stop(self):
        self.write(self.title() + [(address('pause-memory'), body('pause-memory'))])
        code, _, _ = self.run_tool()
        self.assertEqual(code, 1)


if __name__ == '__main__':
    unittest.main()
