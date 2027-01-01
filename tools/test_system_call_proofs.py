"""Tests for tools/system_call_proofs.py and for the records of db/system_call_proofs."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import system_call_proofs as proofs  # noqa: E402

TESTS = {'sys_a_tests': 'Call(NtA); Call(NtAB);'}
KNOWN = {'contract': 'known', 'source': 'XDK documentation', 'unit': ['sys_a_tests']}


def problems(row, name='NtA'):
    return proofs.problems({name: row}, {'NtA', 'NtB'}, TESTS, {'crackdown'})


class Proofs(unittest.TestCase):
    def test_states(self):
        game = [{'title': 'crackdown', 'version': '0.1.1580'}]
        self.assertEqual(proofs.proof(None), 'unrecorded')
        self.assertEqual(proofs.proof(KNOWN), 'unit')
        self.assertEqual(proofs.proof(dict(KNOWN, game=game)), 'game')
        # A guess stays one whatever tests it.
        self.assertEqual(proofs.proof({'contract': 'uncertain', 'unknown': 'x', 'unit': ['sys_a_tests'], 'game': game}), 'uncertain')

    def test_a_good_row_has_no_problem(self):
        self.assertEqual(problems(KNOWN), [])
        self.assertEqual(problems({'contract': 'uncertain', 'unknown': 'the status', 'unit': ['sys_a_tests']}), [])

    def test_problems(self):
        for row in ({**KNOWN, 'contract': 'sure'}, {**KNOWN, 'source': ' '}, {**KNOWN, 'unit': []}, {**KNOWN, 'unit': ['sys_b_tests']},
                    {**KNOWN, 'tested': True}, {'contract': 'uncertain', 'unit': ['sys_a_tests']},
                    {**KNOWN, 'game': [{'title': 'pong', 'version': '0.1.1'}]}, {**KNOWN, 'game': [{'title': 'crackdown'}]}):
            self.assertEqual(len(problems(row)), 1, row)
        self.assertEqual(len(problems(KNOWN, 'NtB')), 1)  # its test does not name it
        self.assertEqual(len(proofs.problems({'NtC': KNOWN}, {'NtA'}, {'sys_a_tests': 'NtC'}, set())), 1)  # not provided

    def test_a_call_is_in_one_family(self):
        with tempfile.TemporaryDirectory() as folder:
            for family in ('a', 'b'):
                (Path(folder) / f'{family}.json').write_text(json.dumps({'NtA': KNOWN}), encoding='utf-8')
            self.assertRaises(ValueError, proofs.load, folder)

    def test_the_records(self):
        self.assertEqual(proofs.main(), 0)

    def test_the_database_carries_them(self):
        rows = proofs.load()
        for call in json.loads((proofs.ROOT / 'db' / 'system_calls.json').read_text(encoding='utf-8')):
            if 'proof' in call:
                self.assertEqual(call['proof'], proofs.proof(rows.get(call['name'])), call['name'])
                self.assertEqual(call['any360'] == 'uncertain', call['proof'] == 'uncertain', call['name'])


if __name__ == '__main__':
    unittest.main()
