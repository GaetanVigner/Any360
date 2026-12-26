#!/usr/bin/env python3
"""tools/ppc_model.py's function index on made-up generated files: each function's text as the file holds it (CRLF read
as LF), the port's extern hooks collected, the index cached in the temp folder and rebuilt when a file changes."""
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ppc_model  # noqa: E402

FIRST = ('#include "ppc.h"\r\n'
         'extern void port_hook(PPCContext& ctx);\r\n'
         'PPC_FUNC_IMPL(__imp__sub_82000000) {\r\n'
         '\tctx.r3.u64 = 1;\r\n'
         '}\r\n'
         '\r\n'
         'DEFINE_REX_FUNC(sub_82000010) {\r\n'
         '\tsub_82000000(ctx, base);\r\n'
         '}\r\n')
SECOND = ('extern uint32_t other_hook(uint32_t a);\n'
          'PPC_FUNC_IMPL(__imp__sub_82000020) {\n'
          '\tctx.r4.u64 = 2;\n'
          '}\n')


class FunctionIndex(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.generated = Path(self.dir.name)
        (self.generated / 'title_recomp.0.cpp').write_bytes(FIRST.encode('utf-8'))
        (self.generated / 'title_recomp.1.cpp').write_bytes(SECOND.encode('utf-8'))
        ppc_model._HOOKS.clear()

    def tearDown(self):
        self.dir.cleanup()

    def test_bodies_and_hooks(self):
        found = ppc_model.functions(self.generated)
        self.assertEqual(sorted(found), ['82000000', '82000010', '82000020'])
        self.assertEqual(found['82000000'], 'PPC_FUNC_IMPL(__imp__sub_82000000) {\n\tctx.r3.u64 = 1;\n}\n')
        self.assertEqual(found['82000010'], 'DEFINE_REX_FUNC(sub_82000010) {\n\tsub_82000000(ctx, base);\n}\n')
        self.assertEqual(found['82000020'], 'PPC_FUNC_IMPL(__imp__sub_82000020) {\n\tctx.r4.u64 = 2;\n}\n')
        self.assertNotIn('82000030', found)
        self.assertIsNone(found.get('82000030'))
        self.assertEqual(ppc_model._HOOKS, {'port_hook', 'other_hook'})

    def test_cache_reused_and_rebuilt(self):
        ppc_model.functions(self.generated)
        ppc_model._HOOKS.clear()
        again = ppc_model.functions(self.generated)
        self.assertEqual(ppc_model._HOOKS, {'port_hook', 'other_hook'})
        self.assertEqual(len(again), 3)
        path = self.generated / 'title_recomp.1.cpp'
        path.write_bytes((SECOND + 'PPC_FUNC_IMPL(__imp__sub_82000030) {\n}\n').encode('utf-8'))
        later = time.time() + 5
        os.utime(path, (later, later))
        rebuilt = ppc_model.functions(self.generated)
        self.assertEqual(rebuilt['82000030'], 'PPC_FUNC_IMPL(__imp__sub_82000030) {\n}\n')

    def test_cache_held_by_another_process(self):
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(tempfile, 'gettempdir', return_value=temp), \
                mock.patch.object(ppc_model.os, 'replace', side_effect=PermissionError):
            found = ppc_model.functions(self.generated)
            self.assertEqual(sorted(found), ['82000000', '82000010', '82000020'])
            self.assertEqual(ppc_model._HOOKS, {'port_hook', 'other_hook'})
            self.assertEqual(list((Path(temp) / 'any360-ppc-model').iterdir()), [])



class Substitutions(unittest.TestCase):
    def test_hand_patch_dropped(self):
        body = '\tif (ctx.r3.u32 != 0) {\n\t\tHandPatchEnsureWritable65(base + ctx.r3.u32, ctx.r5.u32);\n\t}\n'
        for pattern, replacement in ppc_model.SUBSTITUTIONS:
            body = ppc_model.re.sub(pattern, replacement, body, flags=ppc_model.re.M)
        self.assertEqual(body, '\tif (ctx.r3.u32 != 0) {\n\t\t;\n\t}\n')

if __name__ == '__main__':
    unittest.main()
