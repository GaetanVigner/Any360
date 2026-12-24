"""Tests for tools/gpu_units.py and native_roadmap.merge_gpu_usage: python -m unittest discover -s tools -p "test_*.py"."""
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).parent))
import gpu_units  # noqa: E402
import native_roadmap  # noqa: E402


class NoSourceUnits(unittest.TestCase):
    def test_every_no_source_key_is_a_unit(self):
        with mock.patch.object(gpu_units, 'measured_uses', return_value={}):
            ids = {row['id'] for row in gpu_units.build()}
        self.assertEqual(set(gpu_units.NO_SOURCE) - ids, set())

    def test_undrawn_unit_stays_grey(self):
        with mock.patch.object(gpu_units, 'measured_uses', return_value={}):
            rows = {row['id']: row for row in gpu_units.build()}
        row = rows['command processor:SET_STATE']
        self.assertEqual(row['state'], 'nosource')
        self.assertEqual(row['note'], gpu_units.NO_SOURCE['command processor:SET_STATE'])

    def test_drawn_unit_counts_as_missing(self):
        uses = {'command processor:SET_STATE': {'b': 3, 'a': 7}, 'command processor:DRAW_INDX': {'a': 9}}
        with mock.patch.object(gpu_units, 'measured_uses', return_value=uses):
            rows = {row['id']: row for row in gpu_units.build()}
        row = rows['command processor:SET_STATE']
        self.assertEqual(row['state'], 'missing')
        self.assertTrue(row['note'].endswith('; sourced by: a (7), b (3)'))
        self.assertNotIn('sourced by', rows['command processor:DRAW_INDX'].get('note', ''))

    def test_zero_uses_do_not_count(self):
        uses = {'command processor:SET_STATE': {'a': 0}, 'command processor:COND_EXEC': {'a': 0, 'b': 2}}
        with mock.patch.object(gpu_units, 'measured_uses', return_value=uses):
            rows = {row['id']: row for row in gpu_units.build()}
        self.assertEqual(rows['command processor:SET_STATE']['state'], 'nosource')
        self.assertTrue(rows['command processor:COND_EXEC']['note'].endswith('; sourced by: b (2)'))


class MergeUsage(unittest.TestCase):
    def test_titles_replace_only_their_own_counts(self):
        old = {'titles': ['a', 'b'], 'units': {'u1': {'a': 1, 'b': 2}, 'u2': {'b': 5}, 'u3': {'a': 4}}}
        new = {'_comment': 'c', 'titles': ['a', 'c'], 'units': {'u1': {'a': 10, 'c': 1}, 'u4': {'c': 2}}}
        merged = native_roadmap.merge_gpu_usage(old, new)
        self.assertEqual(merged['titles'], ['a', 'b', 'c'])
        self.assertEqual(merged['units'], {'u1': {'a': 10, 'b': 2, 'c': 1}, 'u2': {'b': 5}, 'u4': {'c': 2}})

    def test_empty_old_file(self):
        new = {'_comment': 'c', 'titles': ['a'], 'units': {'u1': {'a': 1}}}
        self.assertEqual(native_roadmap.merge_gpu_usage({}, new)['units'], {'u1': {'a': 1}})


class UsageFromFeatures(unittest.TestCase):
    def usage(self, lines):
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 't-1.txt').write_text(''.join(line + '\n' for line in lines), encoding='utf-8')
            return native_roadmap.gpu_usage_from_features(folder)['units']

    def test_resolve_dest_format_does_not_source_a_grey_unit(self):
        units = self.usage(['feature: resolve source 0 msaa 0 dest format 0 endian 0 exp bias 0 clear 0 x75'])
        self.assertNotIn('texture formats:k_1_REVERSE', units)
        with mock.patch.object(gpu_units, 'measured_uses', return_value=units):
            rows = {row['id']: row for row in gpu_units.build()}
        self.assertEqual(rows['texture formats:k_1_REVERSE']['state'], 'nosource')

    def test_fetch_still_sources_a_grey_unit(self):
        units = self.usage(['feature: ps texture format 0 dim 1 tiled 0 signs 0 exp 0 packed 1 x3'])
        self.assertEqual(units['texture formats:k_1_REVERSE'], {'t': 3})

    def test_resolve_dest_format_counts_for_a_sourced_unit(self):
        units = self.usage(['feature: resolve source 0 msaa 0 dest format 6 endian 0 exp bias 0 clear 0 x4'])
        self.assertEqual(units['texture formats:k_8_8_8_8'], {'t': 4})


if __name__ == '__main__':
    unittest.main()
