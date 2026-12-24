"""Tests for the XDK functions whose binding runs the title's own code (build_db.title_code_getters, the "title_code"
state of db/xdk.json and the progress page): python -m unittest discover -s tools -p "test_*.py"."""
import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import build_db  # noqa: E402
import native_roadmap  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def xdk_rows():
    return json.loads((ROOT / 'db' / 'xdk.json').read_text(encoding='utf-8'))


class TitleCode(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.natives = build_db.NATIVES_H.read_text(encoding='utf-8')
        cls.state = build_db.D3D_STATE_H.read_text(encoding='utf-8')
        cls.getters = build_db.title_code_getters(cls.natives, cls.state)

    def test_database_matches_the_code(self):
        marked = {int(r['titles']['crackdown'], 16) for r in xdk_rows() if r['any360'] == 'title_code'}
        self.assertTrue(self.getters)
        self.assertEqual(marked, set(self.getters),
                         'db/xdk.json and kTitleCode disagree: run python -I tools/build_db.py')

    def test_no_title_code_getter_counts_as_native(self):
        for r in xdk_rows():
            if int(r['titles'].get('crackdown', '0'), 16) in self.getters:
                self.assertEqual(r['any360'], 'title_code', r['name'])

    def test_each_square_carries_its_measure(self):
        for r in xdk_rows():
            if r['any360'] == 'title_code':
                m = r['measured']
                self.assertGreater(m['ns'], 0, r['name'])
                self.assertGreater(m['title_ns'], 0, r['name'])
                self.assertTrue((ROOT / 'docs' / 'perf' / 'archive' / m['archive']).is_dir(), r['name'])

    def test_field_getters_follow_reads(self):
        off = self.natives.replace('kTitleCode = F.Reads();', 'kTitleCode = false;', 1)
        only_render = build_db.title_code_getters(off, self.state)
        self.assertTrue(all(v.startswith('GetRenderState_') for v in only_render.values()))
        self.assertEqual(len(self.getters) - len(only_render),
                         sum(1 for v in self.getters.values() if v.startswith('Field_')))

    def test_render_state_getters_follow_their_flag(self):
        i = self.natives.index('struct GetRenderState {')
        off = self.natives[:i] + self.natives[i:].replace('kTitleCode = true;', 'kTitleCode = false;', 1)
        fields = build_db.title_code_getters(off, self.state)
        self.assertTrue(all(v.startswith('Field_') for v in fields.values()))
        self.assertEqual(len(self.getters) - len(fields), 7)

    def test_an_unread_expression_fails(self):
        odd = self.natives.replace('kTitleCode = F.Reads();', 'kTitleCode = F.Reads() && kOther;', 1)
        with self.assertRaises(ValueError):
            build_db.title_code_getters(odd, self.state)

    def test_left_out_of_the_shares(self):
        progress = json.loads((ROOT / 'docs' / 'progress.json').read_text(encoding='utf-8'))
        rows = xdk_rows()
        title_code = sum(1 for r in rows if r['any360'] == 'title_code')
        self.assertEqual(progress['xdk']['title_code'], title_code)
        self.assertEqual(progress['xdk']['total'], len(rows) - title_code)
        self.assertTrue(all(native_roadmap.batch_kind('xdk', r) is None for r in rows if r['any360'] == 'title_code'))


    def test_no_port_lists_one_as_ready(self):
        title_code = {r['name'] for r in xdk_rows() if r['any360'] == 'title_code'}
        platform = json.loads((ROOT / 'db' / 'platform_functions.json').read_text(encoding='utf-8'))
        for title, t in platform['titles'].items():
            self.assertFalse(title_code & set(t.get('ready', [])), title)

if __name__ == '__main__':
    unittest.main()
