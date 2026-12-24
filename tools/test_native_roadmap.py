"""Tests for native_roadmap (its tracked list, its count of call sites): python -m unittest discover -s tools -p "test_*.py"."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import native_roadmap  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def owners():
    return json.loads((ROOT / 'db' / 'roadmap_owners.json').read_text(encoding='utf-8'))


class TrackedList(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.db = native_roadmap.tracked_db()
        cls.batches, cls.shares = native_roadmap.tracked_batches(cls.db, owners())

    def test_shares_equal_progress_json(self):
        progress = json.loads((ROOT / 'docs' / 'progress.json').read_text(encoding='utf-8'))
        expected = {
            'system calls': (progress['system_calls']['native'] + progress['system_calls']['ported'],
                             progress['system_calls']['total']),
            'instructions': (progress['instructions']['native'], progress['instructions']['total']),
            'xdk': (progress['xdk']['native'] + progress['xdk']['ported'], progress['xdk']['total']),
            'gpu': (progress['gpu']['native'], progress['gpu']['counted']),
        }
        for section, (done, total) in expected.items():
            share = self.shares[section]
            self.assertEqual((share['done'], share['total']), (done, total), section)
            self.assertEqual(share['share'], native_roadmap.progress_page.pct(done, total), section)

    def test_batches_add_up_to_every_counted_square(self):
        counted = sum(s['total'] for s in self.shares.values())
        self.assertEqual(sum(b['total'] for b in self.batches), counted)
        left = sum(s['total'] - s['done'] for s in self.shares.values())
        self.assertEqual(sum(b['left'] for b in self.batches), left)

    def test_order_follows_the_batch_kinds(self):
        kinds = [b['kind'] for b in self.batches]
        self.assertEqual([k for i, k in enumerate(kinds) if i == 0 or kinds[i - 1] != k],
                         [k for k in native_roadmap.BATCH_ORDER if k in kinds])
        self.assertEqual([b['order'] for b in self.batches], list(range(1, len(self.batches) + 1)))

    def test_every_batch_has_owner_done_when_and_rule(self):
        for b in self.batches:
            for key in ('owner', 'done_when', 'rule', 'source'):
                self.assertTrue(b[key], (b['batch'], key))

    def test_offline_groups_get_the_offline_answer(self):
        rows = {b['batch']: b for b in self.batches}
        offline = owners()['offline']['done_when']
        self.assertEqual(rows['System calls imported by no known title: xbdm debug monitor']['done_when'], offline)

    def test_network_batch_takes_its_groups_whatever_their_use(self):
        network = owners()['network']
        rows = {b['kind']: b for b in self.batches}
        calls = [r for r in self.db['system calls'] if native_roadmap.in_network(r, network)]
        self.assertEqual(rows['network']['total'], len(calls))
        self.assertTrue(any(r['name'].startswith('XamSession') for r in calls))
        self.assertEqual(rows['network']['note'], owners()['batches']['network']['state'])
        self.assertFalse(any(b['kind'] == 'syscalls-unused' and b['batch'].endswith(': xam live') for b in self.batches))

    def test_messages_and_stubs_count_in_the_network_batch(self):
        network = owners()['network']
        messages = [r for r in self.db['system calls'] if r['kind'] == 'message']
        seed = json.loads((ROOT / 'db' / 'xmsg_seed.json').read_text(encoding='utf-8'))['messages']
        self.assertEqual(len(messages), len(seed))
        self.assertTrue(all(native_roadmap.in_network(r, network) for r in messages))
        stubs = [r for r in self.db['system calls'] if r['any360'] == 'stub']
        self.assertTrue(stubs)
        for r in stubs:
            self.assertEqual(native_roadmap.progress_state('system calls', r), ('stub', False))
            self.assertTrue(r['note'])

    def test_a_unit_in_no_batch_fails(self):
        db = {k: list(v) for k, v in self.db.items()}
        db['gpu'] = db['gpu'] + [{'id': 'x', 'name': 'x', 'family': 'f', 'state': 'odd'}]
        original = native_roadmap.batch_kind
        try:
            native_roadmap.batch_kind = lambda section, row, network=None: None if row.get('id') == 'x' else original(section, row, network)
            with self.assertRaises(ValueError):
                native_roadmap.tracked_batches(db, owners())
        finally:
            native_roadmap.batch_kind = original

    def test_a_batch_kind_without_owner_fails(self):
        data = owners()
        del data['batches']['gpu']
        with self.assertRaises(ValueError):
            native_roadmap.tracked_batches(self.db, data)


class CallSites(unittest.TestCase):
    def test_counts_the_calls_of_every_function(self):
        with tempfile.TemporaryDirectory() as folder:
            first, second = Path(folder, 'default'), Path(folder, 'module')
            first.mkdir()
            second.mkdir()
            (first / 'title_recomp.0.cpp').write_text(
                'DEFINE_REX_FUNC(sub_82000100) {\n\tsub_82000200(ctx, base);\n\tsub_82000200(ctx, base);\n'
                '\t__imp__sub_82000300(ctx, base);\n\tauto* f = &sub_82000400;\n}\n')
            (first / 'title_recomp.1.cpp').write_text('\tsub_82000200(ctx, base);\n\tsub_8200020A(ctx, base);\n')
            (first / 'title_init.cpp').write_text('\tsub_82000200(ctx, base);\n')
            (second / 'module_recomp.0.cpp').write_text('\tsub_82000200(ctx, base);\n')
            one = native_roadmap.call_sites(str(first))
            self.assertEqual(one, {'82000200': 3, '8200020A': 1})
            self.assertEqual(one['82000100'], 0)
            self.assertEqual(native_roadmap.call_sites([str(first), str(second)]), {'82000200': 4, '8200020A': 1})


if __name__ == '__main__':
    unittest.main()
