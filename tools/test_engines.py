#!/usr/bin/env python3
"""tools/engines.py: the merge of a matching session's rows, the checks, and the committed data and page."""
import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import engines  # noqa: E402

ROWS = {'libraries': [{'library': 'Bink', 'kind': 'middleware', 'titles': {'gta4': {'xbox_version': None, 'pc_version': '1.9r'}}}],
        'functions': [
            {'library': 'Bink', 'db_id': 'bink:1', 'name': 'BinkOpen', 'titles': {'gta4': ['0x82000010']}, 'status': 'vérifié'},
            {'library': 'Bink', 'db_id': None, 'name': 'BinkOpen', 'titles': {'codbo': ['0x82000020']}, 'status': 'vérifié'},
            {'library': 'Bink', 'db_id': None, 'name': 'BinkWait', 'titles': {'gta4': ['0x82000030']}, 'status': 'hypothèse'}]}


class Engines(unittest.TestCase):
    def test_merge(self):
        data = engines.merge({}, ROWS)
        self.assertEqual(data['functions'][0], {
            'library': 'Bink', 'name': 'BinkOpen', 'state': 'identified',
            'titles': {'codbo': ['0x82000020'], 'gta4': ['0x82000010']}, 'db_ids': ['bink:1']})
        self.assertEqual(data['functions'][1]['state'], 'hypothesis')
        self.assertEqual(data['libraries'][0]['titles'], {'gta4': {'pc': '1.9r'}})
        self.assertEqual(engines.merge(data, ROWS), data)  # the same rows again change nothing
        self.assertEqual(engines.merge(data, {'libraries': [], 'functions': []}), data)

    def test_problems(self):
        data = engines.merge({}, ROWS)
        self.assertEqual(engines.problems(data, {'bink:1'}, {'gta4', 'codbo'}), [])
        data['functions'][1]['titles']['gta4'] = ['0x82000010']
        self.assertEqual(len(engines.problems(data, set(), {'gta4'})), 3)  # no id, two names, unknown title

    def test_committed(self):
        data = json.loads(engines.DATA.read_text(encoding='utf-8'))
        titles = {path.name for path in (engines.ROOT / 'titles').iterdir() if path.is_dir()}
        ids = engines.library_ids()
        self.assertTrue(ids)
        self.assertEqual(engines.problems(data, ids, titles), [])
        self.assertEqual(engines.PAGE.read_text(encoding='utf-8'), engines.page(data))


if __name__ == '__main__':
    unittest.main()
