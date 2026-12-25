#!/usr/bin/env python3
"""db/native_proofs.json's shape and meaning (tools/native_proofs.py): every rule on made-up entries, then the file.

    python -I tools/test_native_proofs.py
"""
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import native_proofs  # noqa: E402

NATIVES = {'floor': {'crackdown': '0x82AB5EC8', 'tdu': '0x82640E98'}, 'D3D_KickOff': {'simpsons': '0x8244E0A8'},
           'SwitchToFiber': {'forza2': '0x82756590'}}
BINDINGS = {'floor': {'bind': ['ANY360_XDK_BIND(<address>, CrtFloorNative)']},
            'D3D_KickOff': {'bind': ['ANY360_D3D_BIND(<address>, SegmentSubmitOrOriginal)']},
            'SwitchToFiber': {'bind': ['ANY360_XDK_BIND(<address>, XapiSwitchToFiber)']}}
TITLES = {'crackdown', 'tdu', 'simpsons', 'forza2'}
VERIFY = {'native': 'floor', 'title': 'crackdown', 'address': '0x82AB5EC8', 'kind': 'verify', 'count': 'address',
          'compared': 5, 'declined': 0, 'different': 0, 'version': '0.1.1324', 'date': '2026-12-25', 'evidence': 'a log'}
OWN = {k: v for k, v in dict(VERIFY, kind='own_code', version='0.1.1298').items() if k != 'count'}
FINDING = {'native': 'floor', 'title': 'tdu', 'address': '0x82640E98', 'kind': 'wrong', 'fixed': 'no', 'compared': 9,
           'different': 2, 'note': 'a sign', 'evidence': 'a log'}


def found(proofs=(), findings=()):
    return native_proofs.problems({'proofs': list(proofs), 'findings': list(findings)}, NATIVES, TITLES, BINDINGS)


class Proofs(unittest.TestCase):
    def test_right(self):
        self.assertEqual(found([VERIFY, OWN, dict(OWN, title='tdu', address='0x82640E98', version='unknown',
                                                  declined='unknown', speed=0.8, settings=['any360_xdk_unchecked'])],
                               [FINDING, {k: v for k, v in dict(FINDING, title='any', kind='trap').items()
                                          if k not in ('address', 'compared', 'different')}]), [])
        self.assertEqual(found([dict(VERIFY, count='only', version='0.1.1204')]), [])
        self.assertEqual(found([dict(VERIFY, address='0x82ABFFF0', copy=True)]), [])

    def test_not_a_proof(self):
        for change, text in (({'compared': 0}, 'no call compared'), ({'compared': 'at least 256'}, 'no call compared'),
                             ({'compared': True}, 'no call compared'), ({'different': 1}, '1 different'),
                             ({'count': 'shared'}, 'a shared count'), ({'version': '0.1.1204'}, 'no count by address'),
                             ({'address': '0x82AB5EC9'}, 'has it at 0x82AB5EC8'), ({'address': '82AB5EC8'}, 'address:'),
                             ({'copy': True}, 'has it at'), ({'title': 'halo'}, 'no such title'),
                             ({'title': 'simpsons'}, 'no address for it'), ({'native': 'ceil'}, 'not in db/xdk.json'),
                             ({'kind': 'read'}, "kind 'read'"), ({'date': '2026-13-01'}, 'date'),
                             ({'version': 'main'}, 'version'), ({'evidence': ' '}, 'no evidence'),
                             ({'declined': -1}, 'declined'), ({'note': 'x'}, 'unknown field note'),
                             ({'speed': 0}, 'speed'), ({'settings': 'x'}, 'settings')):
            with self.subTest(change=change):
                self.assertTrue(any(text in p for p in found([dict(VERIFY, **change)])), found([dict(VERIFY, **change)]))

    def test_count_belongs_to_a_verify(self):
        self.assertTrue(found([{k: v for k, v in VERIFY.items() if k != 'count'}]))
        self.assertTrue(found([dict(OWN, count='only')]))

    def test_every_field_is_needed(self):
        for field in native_proofs.PROOF_FIELDS:
            with self.subTest(field=field):
                self.assertTrue(found([{k: v for k, v in VERIFY.items() if k != field}]))

    def test_handlers_the_verify_does_not_compare(self):
        kick = dict(VERIFY, native='D3D_KickOff', title='simpsons', address='0x8244E0A8')
        fiber = dict(VERIFY, native='SwitchToFiber', title='forza2', address='0x82756590')
        for e in (kick, fiber):
            self.assertTrue(any('does not compare' in p for p in found([e])))
        case = {k: v for k, v in dict(kick, kind='selftest').items() if k != 'count'}
        self.assertEqual(found([case]), [])

    def test_twice(self):
        self.assertTrue(any('twice' in p for p in found([VERIFY, dict(VERIFY, compared=9)])))
        self.assertEqual(found([VERIFY, dict(VERIFY, version='0.1.1330')]), [])

    def test_findings(self):
        for change in ({'fixed': 'soon'}, {'kind': 'odd'}, {'different': 10}, {'note': ''}, {'title': 'any'},
                       {'kind': 'slower', 'speed': 1.2}, {'address': '0x82640E99'}):
            with self.subTest(change=change):
                self.assertTrue(found(findings=[dict(FINDING, **change)]))

    def test_dump(self):
        data = {'_comment': 'c', 'proofs': [VERIFY, dict(OWN, native='D3D_KickOff')], 'findings': [FINDING]}
        text = native_proofs.dump(data)
        self.assertEqual(json.loads(text)['proofs'][1], VERIFY)
        self.assertEqual(sum('"native"' in line for line in text.splitlines()), 3)
        self.assertEqual(native_proofs.dump(json.loads(text)), text)
        empty = native_proofs.dump({'_comment': 'c', 'proofs': [], 'findings': []})
        self.assertEqual(json.loads(empty)['proofs'], [])

    def test_repository(self):
        self.assertEqual(native_proofs.repository_problems(), [])
        text = native_proofs.PROOFS.read_text(encoding='utf-8')
        self.assertEqual(native_proofs.dump(json.loads(text)), text)


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
