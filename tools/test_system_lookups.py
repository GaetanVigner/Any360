"""Tests for the by-ordinal lookups of db/system_lookups.json as db/system_calls.json carries them."""
import json
import unittest
from pathlib import Path

DB = Path(__file__).resolve().parent.parent / 'db'


def load(name):
    return json.loads((DB / name).read_text(encoding='utf-8'))


class Lookups(unittest.TestCase):
    def test_every_lookup_is_on_its_row(self):
        rows = {(r['library'], r['ordinal']): r for r in load('system_calls.json') if r['kind'] != 'message'}
        for library, ordinals in load('system_lookups.json').items():
            if library.startswith('_'):
                continue
            for ordinal, titles in ordinals.items():
                self.assertEqual(rows[(library, int(ordinal))].get('looked_up'), titles, f'{library} {ordinal}')

    def test_no_row_carries_a_lookup_the_file_does_not_have(self):
        lookups = load('system_lookups.json')
        for r in load('system_calls.json'):
            if 'looked_up' in r:
                self.assertIn(str(r['ordinal']), lookups.get(r['library'], {}), r['name'])


if __name__ == '__main__':
    unittest.main()
