#!/usr/bin/env python3
"""tools/d3d_layout_header.py: the tests' files are what the titles' d3d_layout.json give; a header says which runtime
it is (variant), gives every field of D3dLayout the title's or unread value, and never a dirty group's reference place
for one that was not read.

    python tools/test_d3d_layout_header.py
"""
import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import d3d_dirty  # noqa: E402
import d3d_layout_header as lh  # noqa: E402
import d3d_layout_map as lm  # noqa: E402

TITLES = sorted(p.parent.name for p in (lh.ROOT / 'titles').glob('*/d3d_layout.json'))


def values(title):
    return {f: int(v, 0) for f, v in re.findall(r'l\.([\w\[\]]+) = (0x[0-9A-F]+|\d+)u;', lh.title_header(title))}


class Headers(unittest.TestCase):
    def test_tests_files(self):
        tests = lh.ROOT / 'layer' / 'xdk' / 'tests'
        for name, text in (('d3d_title_layouts.inc', lh.tests_file()), ('d3d_title_binding_layouts.inc', lh.binding_file())):
            self.assertEqual((tests / name).read_text(encoding='utf-8'), text, name)

    def test_every_field(self):
        fields = set(lm.layout_defaults())
        for title in TITLES:
            self.assertEqual(set(values(title)), fields, title)

    def test_variant(self):
        for title in TITLES:
            v = values(title)
            places = [(v[f'dirty_word[{i}]'], v[f'dirty_top[{i}]']) for i in range(len(d3d_dirty.GROUPS))]
            moved = places != [(g[1], g[2]) for g in d3d_dirty.GROUPS]
            read = lh.load(title)['fields']
            bits = any(f not in read or read[f]['value'] != read[f]['reference'] for f in lm.BITS)
            self.assertEqual(v['variant'], 5 + (2 if moved else 0) + (8 if bits else 0), title)
            for i, place in enumerate(places):
                if f'dirty_word[{i}]' not in read:
                    self.assertEqual(place, (lh.UNKNOWN, lh.UNKNOWN), title)

    def test_an_unread_dirty_word(self):
        data = lh.load('crackdown' if 'crackdown' in TITLES else 'fable2')
        own = lh.variant(data)
        self.assertEqual(own & 5, 5)
        for word in ('state_dirty', 'fetch_dirty', 'constant_dirty'):
            fields = {f: e for f, e in data['fields'].items() if f != word}
            self.assertEqual(lh.variant(dict(data, fields=fields)), own | 2, word)

    def test_flag_bits(self):
        reference = {f: {'value': v, 'reference': v} for f, v in lm.layout_defaults().items() if isinstance(v, int)}
        self.assertEqual(lh.variant({'fields': reference}) & 12, 4)
        for f in lm.BITS:
            unread = {k: e for k, e in reference.items() if k != f}
            moved = dict(reference, **{f: dict(reference[f], value=reference[f]['value'] ^ 1)})
            self.assertEqual(lh.variant({'fields': unread}) & 12, 12, f)
            self.assertEqual(lh.variant({'fields': moved}) & 12, 12, f)
        source = (lh.ROOT / 'layer/xdk/include/any360/xdk/d3d_state.h').read_text(encoding='utf-8')
        table = source[source.index('kD3dFlagBits[] = {'):]
        self.assertEqual(set(re.findall(r'D3dLayout::(\w+)', table[:table.index('};')])), set(lm.BITS))

    def test_layout_version(self):
        source = (lh.ROOT / 'layer/xdk/include/any360/xdk/d3d_state.h').read_text(encoding='utf-8')
        self.assertEqual(re.findall(r'kD3dLayoutVersion = (\d+);', source), [str(lh.LAYOUT_VERSION)])
        for title in TITLES:
            self.assertEqual(lh.title_header(title).count(f'any360::xdk::D3dTitleLayout<{lh.LAYOUT_VERSION}>'), 2, title)
        # A field added to D3dLayout: another version (d3d_state.h, d3d_layout_header.py), and its count here.
        self.assertEqual((lh.LAYOUT_VERSION, len(lm.layout_defaults())), (1, 190))

    def test_groups_table(self):
        source = (lh.ROOT / 'layer/xdk/include/any360/xdk/d3d_state.h').read_text(encoding='utf-8')
        table = source[source.index('kD3dDirtyGroups[kD3dDirtyGroupCount] = {'):]
        rows = [tuple(map(int, r)) for r in re.findall(r'\{(\d+), (\d+), (\d+)\}', table[:table.index('};')])]
        self.assertEqual(rows, [((g[1] - 16) // 8, g[2], g[3]) for g in d3d_dirty.GROUPS])


if __name__ == '__main__':
    unittest.main()
