"""Tests for tools/bench_history.py: python -I tools/test_bench_history.py."""
import argparse
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).parent))
import bench_history as bh  # noqa: E402


def record(lane='small', mask=None, fps=100.0, sha='aaaaaaa'):
    row = {'scene': 'city', 'lane': lane, 'sha': sha, 'label': 'one', 'fps': fps, 'p1_fps': fps / 2, 'p10_fps': fps / 1.5,
           'median_ms': 1000 / fps, 'cpu_pct': 100.0, 'private_mb': 900.0}
    return row if mask is None else {**row, 'mask': mask}


class Masks(unittest.TestCase):
    def test_a_result_without_a_mask_ran_on_its_lanes_mask_of_then(self):
        self.assertEqual(bh.mask_of(record()), '0x3')
        self.assertEqual(bh.mask_of(record('a')), '0xFF')
        self.assertEqual(bh.mask_of(record(mask='0x5000')), '0x5000')
        self.assertEqual(bh.mask_of(record('a', mask='0xff')), '0xFF')

    def test_the_small_lane_runs_on_the_radeons_cores(self):
        self.assertEqual(bh.LANES['small'], ('0x5000', 'Radeon'))

    def test_results_on_different_masks_are_refused(self):
        bh.same_conditions([record(), record(mask='0x3')])
        with self.assertRaisesRegex(ValueError, '0x3, 0x5000'):
            bh.same_conditions([record(), record(mask='0x5000')])

    def test_the_kept_results_have_one_mask_a_lane(self):
        rows = [json.loads(line) for line in bh.RESULTS.read_text(encoding='utf-8').splitlines() if line.strip()]
        self.assertEqual({(r['lane'], bh.mask_of(r)) for r in rows if 'mask' not in r}, {('a', '0xFF'), ('small', '0x3')})

    def test_a_chart_a_mask(self):
        rows = [record(fps=100.0), record(mask='0x5000', fps=200.0)]
        with tempfile.TemporaryDirectory() as folder:
            history = Path(folder)
            (history / 'results.jsonl').write_text('\n'.join(map(json.dumps, rows)) + '\n', encoding='utf-8')
            with mock.patch.multiple(bh, HISTORY=history, RESULTS=history / 'results.jsonl',
                                     read_commits=lambda path: [('aaaaaaa', 'one')]), \
                    contextlib.redirect_stdout(io.StringIO()):
                bh.chart(argparse.Namespace(commits=''))
            self.assertEqual({p.name for p in history.glob('*.svg')}, {'city-small.svg', 'city-small-0x5000.svg'})
            text = (history / 'README.md').read_text(encoding='utf-8')
            before, after = text.index('processors 0x3'), text.index('processors 0x5000')
            self.assertIn('| 100.0 |', text[before:after])
            self.assertNotIn('| 200.0 |', text[before:after])
            self.assertIn('| 200.0 |', text[after:])


if __name__ == '__main__':
    unittest.main()
