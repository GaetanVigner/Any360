#!/usr/bin/env python3
"""tools/d3d_link_shaders.py on each title's generated code on this machine: one LinkShaders at most, its parameters among
the ones known here, the same function with one parameter's place changed refused or read as changed, and a changed
instruction refused.

    python tools/test_d3d_link_shaders.py
"""
import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_link_shaders as ls  # noqa: E402
from d3d_texture_models import folders  # noqa: E402

FORMS = {(3, None, 20, 9), (3, 8, 20, 9), (4, 8, 20, 9), (3, 0, 16, 10), (4, 0, 16, 10)}


def form(build):
    return build['first'], build['no_link_byte'], build['counts'], build['outputs']


class LinkShaders(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.found = []
        for title in sorted(p.name for p in (ROOT / 'titles').iterdir() if p.is_dir()):
            for generated in folders(title):
                build = ls.recognise(generated)
                if build:
                    cls.found.append((title, generated, build))

    def test_forms(self):
        for title, generated, build in self.found:
            self.assertIn(form(build), FORMS, f'{title} {generated}')
            byte = '::any360::host::rexglue::d3d_draw::kNoLinkByteUnread' if build['no_link_byte'] is None else build['no_link_byte']
            self.assertEqual(ls.handler(build), f"LinkShadersWith<{build['first']}, {byte}, {build['counts']}, {build['outputs']}>")

    def changed(self, build, generated, edit):
        """What the tool reads from the function and the two it calls, the instructions of the first through `edit`."""
        funcs = ls.functions(generated)
        root = funcs[build['function']]
        calls = {int(m.group(1), 16) for m in map(ls.CALL.match, root[2:]) if m}
        with tempfile.TemporaryDirectory() as folder:
            text = ''
            for address, body in sorted((a, funcs[a]) for a in calls | {build['function']}):
                body = edit(list(body)) if address == build['function'] else body
                text += f'DEFINE_REX_FUNC(sub_{address:08X}) {{\n' + ''.join(f'\t// {i}\n' for i in body) + '}\n'
            (Path(folder) / 'title_recomp.0.cpp').write_text(text, encoding='utf-8')
            return ls.recognise(folder)

    def test_a_changed_function(self):
        for title, generated, build in self.found:
            self.assertEqual(self.changed(build, generated, lambda body: body), build, title)
            counts = re.compile(r'^(lwz r\d+,)%d(\(r(?:30|31|3|4|6|7)\))$' % build['counts'])
            with self.assertRaises(ls.Unrecognised, msg=title):
                self.changed(build, generated, lambda body: [counts.sub(r'\g<1>12\2', i) for i in body])
            with self.assertRaises(ls.Unrecognised, msg=title):
                self.changed(build, generated, lambda body: body[:20] + ['nop'] + body[20:])


if __name__ == '__main__':
    unittest.main()
