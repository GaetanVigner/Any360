"""Tests for tools/gpu_units.py and native_roadmap.merge_gpu_usage: python -m unittest discover -s tools -p "test_*.py"."""
import sys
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


if __name__ == '__main__':
    unittest.main()
