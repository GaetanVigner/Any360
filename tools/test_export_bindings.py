"""Every system call any360::sys provides (ANY360_SYS_EXPORT in layer/sys/ppc/exports.cpp) reaches a title through one
of the lists it includes: system_exports.inc, display_exports.inc, ANY360_REXGLUE_GRAPHICS_EXPORTS or VdSwap's own
binding (rexglue.h), once; or it is in EXCEPTIONS with the reason. A call of unknown_calls.inc is in kExports, and in
those lists only if a title imports it. Guest DLL modules forward every list
(module_imports.inc). The generated lists match tools/gen_host_binding.py's output."""

import json
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from gen_host_binding import export_names, unknown_names  # noqa: E402

HOST = ROOT / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' / 'host'
# Exports no list binds, each with its reason.
EXCEPTIONS = {}


def bound():
    """Each bound name with the lists binding it."""
    lists = {}
    for inc in ('system_exports.inc', 'display_exports.inc'):
        for name in re.findall(r'^ANY360_REXGLUE_BIND_\w+\((\w+)', (HOST / inc).read_text(encoding='utf-8'), re.M):
            lists.setdefault(name, []).append(inc)
    header = (HOST / 'rexglue.h').read_text(encoding='utf-8')
    macro = re.search(r'#define ANY360_REXGLUE_GRAPHICS_EXPORTS\(\)((?:[^\n]*\\\n)*[^\n]*)', header).group(1)
    for name in re.findall(r'ANY360_REXGLUE_BIND_GRAPHICS\((\w+)\)', macro) + ['VdSwap']:
        lists.setdefault(name, []).append('rexglue.h')
    return lists


def imported():
    """The calls a title imports."""
    calls = json.loads((ROOT / 'db' / 'system_calls.json').read_text(encoding='utf-8'))
    return {c['name'] for c in calls if c.get('titles')}


class ExportBindings(unittest.TestCase):
    def test_every_export_bound_once_or_excepted(self):
        lists = bound()
        names = export_names()
        left_out = set(unknown_names()) - imported()
        unbound = [n for n in names if n not in lists and n not in EXCEPTIONS and n not in left_out]
        self.assertEqual(unbound, [], 'exports no list binds (bind them, or add them to EXCEPTIONS with the reason)')
        twice = {n: l for n, l in lists.items() if len(l) > 1}
        self.assertEqual(twice, {}, 'exports bound by more than one list')
        self.assertEqual(sorted(set(lists) - set(names)), [], 'bindings naming no export')
        stale = sorted(n for n in EXCEPTIONS if n in lists or n not in names)
        self.assertEqual(stale, [], 'exceptions now bound or naming no export')
        self.assertTrue(all(EXCEPTIONS.values()), 'an exception without its reason')

    def test_unknown_calls_in_kexports(self):
        text = (ROOT / 'layer' / 'sys' / 'ppc' / 'exports.cpp').read_text(encoding='utf-8')
        table = text[text.index('const Export kExports[] = {'):text.index('const unsigned kExportCount')]
        for line in ('#define ANY360_UNKNOWN_CALL(name, code, family) ANY360_SYS_ENTRY(name),',
                     '#define ANY360_UNKNOWN_KEEP(name, family) ANY360_SYS_ENTRY(name),',
                     '#include "any360/sys/unknown_calls.inc"'):
            self.assertIn(line + '\n', table)

    def test_imported_unknown_call_bound(self):
        self.assertIn('NetDll_XNetSetOpt', imported())
        self.assertEqual(bound().get('NetDll_XNetSetOpt'), ['system_exports.inc'])
        self.assertEqual(sorted((set(unknown_names()) & imported()) - set(bound())), [])

    def test_unimported_unknown_call_not_bound(self):
        self.assertIn('XAudioRenderDriverLock', unknown_names())
        self.assertNotIn('XAudioRenderDriverLock', imported())
        self.assertNotIn('XAudioRenderDriverLock', bound())
        self.assertEqual(sorted((set(unknown_names()) - imported()) & set(bound())), [])

    def test_a_looked_up_unknown_call_stays_not_found(self):
        # XexGetProcedureAddress answers with what an override registered.
        calls = json.loads((ROOT / 'db' / 'system_calls.json').read_text(encoding='utf-8'))
        looked_up = {c['name'] for c in calls if c.get('looked_up') and not c['titles']} & set(unknown_names())
        self.assertIn('XInputdFFSetRumble', looked_up)
        self.assertEqual(sorted(looked_up & set(bound())), [])

    def test_every_binding_skippable(self):
        for inc in ('system_exports.inc', 'display_exports.inc'):
            lines = (HOST / inc).read_text(encoding='utf-8').splitlines()
            for i, line in enumerate(lines):
                m = re.match(r'ANY360_REXGLUE_BIND_\w+\((\w+)', line)
                if m:
                    self.assertEqual(lines[i - 1], f'#ifndef ANY360_REXGLUE_SKIP_{m.group(1)}', f'{inc}: {m.group(1)}')
                    self.assertEqual(lines[i + 1], '#endif', f'{inc}: {m.group(1)}')

    def test_display_routing(self):
        text = (HOST / 'display_exports.inc').read_text(encoding='utf-8')
        for name in ('VdQueryVideoMode', 'XGetVideoMode', 'VdGetCurrentDisplayInformation', 'VdInitializeEDRAM',
                     'VdPersistDisplay'):
            self.assertIn(f'\nANY360_REXGLUE_BIND_DISPLAY({name})\n', text)

    def test_modules_forward_every_list(self):
        text = (HOST / 'module_imports.inc').read_text(encoding='utf-8')
        for line in ('#include "any360/host/system_exports.inc"', 'ANY360_REXGLUE_GRAPHICS_EXPORTS()',
                     'ANY360_REXGLUE_BIND_GRAPHICS(VdSwap)', '#include "any360/host/display_exports.inc"'):
            self.assertIn(line + '\n', text)
        for macro in ('SYSTEM', 'HANDLE', 'HANDLE_AT', 'PATH', 'BOTH', 'TLS_GET', 'GRAPHICS', 'DISPLAY'):
            self.assertIn(f'#define ANY360_REXGLUE_BIND_{macro}(name', text)

    def test_modules_get_every_call_the_executable_gets(self):
        text = (HOST / 'module_imports.inc').read_text(encoding='utf-8')
        forwarded = set()
        for inc in re.findall(r'^#include "any360/host/(\w+\.inc)"', text, re.M):
            forwarded |= set(re.findall(r'^ANY360_REXGLUE_BIND_\w+\((\w+)', (HOST / inc).read_text(encoding='utf-8'),
                                        re.M))
        if 'ANY360_REXGLUE_GRAPHICS_EXPORTS()' in text:
            forwarded |= {n for n, l in bound().items() if l == ['rexglue.h'] and n != 'VdSwap'}
        forwarded |= set(re.findall(r'^ANY360_REXGLUE_BIND_GRAPHICS\((\w+)\)', text, re.M))
        self.assertEqual(sorted(set(bound()) - forwarded), [], 'calls a guest DLL module does not forward')

    def test_generated_lists_current(self):
        with tempfile.TemporaryDirectory() as out:
            subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'gen_host_binding.py'), out], check=True,
                           capture_output=True)
            for inc in ('system_exports.inc', 'display_exports.inc'):
                self.assertEqual((HOST / inc).read_text(encoding='utf-8'),
                                 (pathlib.Path(out) / inc).read_text(encoding='utf-8'),
                                 f'{inc} differs from gen_host_binding.py output')


if __name__ == '__main__':
    unittest.main()
