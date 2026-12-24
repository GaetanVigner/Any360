"""Tests for tools/coverage.py's functions blocking a port (docs/coverage/blockers.json).

    python -I tools/test_coverage_blockers.py
"""
import copy
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import coverage as cov  # noqa: E402

TOOL = Path(__file__).resolve().parent / 'coverage.py'
REPO_BLOCKERS = Path(__file__).resolve().parent.parent / 'docs' / 'coverage' / 'blockers.json'


def entry(**fields):
    e = {'kind': 'missing', 'name': 'SwitchToFiber', 'library': 'xapi', 'family': 'fibers', 'titles': ['forza2', 'farcry3'],
         'state': 'missing', 'version': None}
    e.update(fields)
    return e


class CheckBlockers(unittest.TestCase):
    def test_valid(self):
        entries = [entry(addresses={'forza2': '82756590'}), entry(name='DeleteFiber'),
                   entry(name='CreateFiber', state='done', version='0.1.900')]
        self.assertEqual(cov.check_blockers(entries), entries)

    def test_rejects(self):
        bad = {
            'unknown key': entry(extra=1),
            'no titles': entry(titles=[]),
            'title id': entry(titles=['Forza 2']),
            'state': entry(state='blocking'),
            'done without version': entry(state='done'),
            'done bad version': entry(state='done', version='v0.1'),
            'version while open': entry(version='0.1.900'),
            'address of a title not blocked': entry(addresses={'crackdown': '82000000'}),
            'address format': entry(addresses={'forza2': '0x82756590'}),
            'empty family': entry(family=''),
            'no kind': {k: v for k, v in entry().items() if k != 'kind'},
            'unknown kind': entry(kind='slow'),
            'wrong without symptom': entry(kind='wrong', state='open'),
            'wrong with a missing state': entry(kind='wrong', state='missing', symptom='hangs'),
            'done wrong without test': entry(kind='wrong', state='done', version='0.1.900', symptom='hangs'),
            'symptom on two lines': entry(kind='gpu', state='open', symptom='black\nscreen'),
            'empty test': entry(kind='codegen', state='open', symptom='wrong sum', test=''),
        }
        for label, e in bad.items():
            with self.subTest(label), self.assertRaises(ValueError):
                cov.check_blockers([e])
        with self.assertRaises(ValueError):
            cov.check_blockers([entry(), entry()])

    def test_repository_file(self):
        entries = cov.load_blockers(REPO_BLOCKERS)
        self.assertEqual(cov.dump_blockers(entries), REPO_BLOCKERS.read_text(encoding='utf-8'))
        fibers = {e['name'] for e in entries if e['family'] == 'fibers'}
        self.assertTrue({'CreateFiber', 'ConvertThreadToFiber', 'SwitchToFiber', 'DeleteFiber'} <= fibers)
        self.assertTrue(all(e['kind'] == 'missing' for e in entries if e['family'] == 'fibers'))
        self.assertIn('KeSetEvent', {e['name'] for e in entries if e['kind'] == 'wrong'})


class MarkDone(unittest.TestCase):
    def test_family_and_name(self):
        entries = [entry(), entry(name='DeleteFiber'), entry(name='XamFoo', library='xam', family='xam')]
        self.assertEqual(cov.mark_done(entries, {'fibers'}, '0.1.900'), 2)
        self.assertEqual([(e['state'], e['version']) for e in entries],
                         [('done', '0.1.900'), ('done', '0.1.900'), ('missing', None)])
        self.assertEqual(cov.mark_done(entries, {'fibers'}, '0.1.901'), 0)
        self.assertEqual(entries[0]['version'], '0.1.900')
        self.assertEqual(cov.mark_done(entries, {'XamFoo'}, '0.1.902'), 1)
        cov.check_blockers(entries)

    def test_rejects(self):
        entries = [entry()]
        with self.assertRaises(ValueError):
            cov.mark_done(entries, {'nothing'}, '0.1.900')
        with self.assertRaises(ValueError):
            cov.mark_done(entries, {'fibers'}, 'latest')
        self.assertEqual(entries[0]['state'], 'missing')


class Reports(unittest.TestCase):
    def test_per_title_and_markdown(self):
        entries = [entry(addresses={'farcry3': '8363CE50'}), entry(name='XamBar', library='xam', family='xam',
                   titles=['crackdown']), entry(name='DeleteFiber', state='done', version='0.1.900')]
        self.assertEqual([e['name'] for e in cov.blockers_for(entries, 'farcry3')], ['SwitchToFiber'])
        self.assertEqual(cov.blockers_for(entries, 'simpsons'), [])
        md = cov.blockers_markdown(entries)
        self.assertIn('2 open, 1 done', md)
        self.assertIn('farcry3 (`8363CE50`)', md)
        self.assertIn('| fibers | `DeleteFiber` | xapi | forza2, farcry3 | 0.1.900 |', md)
        section = '\n'.join(cov.blockers_section(cov.blockers_for(entries, 'forza2')))
        self.assertIn('| missing | fibers | `SwitchToFiber` | xapi | missing |', section)
        self.assertIn('None open', '\n'.join(cov.blockers_section([])))

    def test_kinds(self):
        entries = [entry(), entry(kind='wrong', name='KeSetEvent', library='xboxkrnl', family='dispatcher',
                                  titles=['farcry3'], state='done', version='0.1.901', symptom='froze in loading',
                                  test='sys_dispatcher_watch_tests'),
                   entry(kind='gpu', name='resolve', library='gpu', family='resolves', titles=['gta4'], state='open',
                         symptom='black water')]
        cov.check_blockers(entries)
        md = cov.blockers_markdown(entries)
        for heading in ('## Missing functions (`missing`)', '## Functions behaving wrongly (`wrong`)',
                        '## Graphics (`gpu`)', '## Recompiled code (`codegen`)'):
            self.assertIn(heading, md)
        self.assertIn('| dispatcher | `KeSetEvent` | xboxkrnl | farcry3 | froze in loading | sys_dispatcher_watch_tests | '
                      '0.1.901 |', md)
        self.assertIn('| resolves | `resolve` | gpu | open | gta4 | black water |', md)
        self.assertIn('| gta4 | `resolve` (gpu) |', md)
        self.assertEqual(cov.mark_done(entries, {'resolve'}, '0.1.950'), 1)
        with self.assertRaises(ValueError):
            cov.check_blockers(entries)

    def test_cli_mark_done(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            entries = [entry(), entry(name='DeleteFiber')]
            (out / 'blockers.json').write_text(cov.dump_blockers(copy.deepcopy(entries)), encoding='utf-8')
            run = subprocess.run([sys.executable, '-I', str(TOOL), '--mark-done', 'fibers', '--version', '0.1.900',
                                  '--out', str(out)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            saved = json.loads((out / 'blockers.json').read_text(encoding='utf-8'))
            self.assertEqual({e['state'] for e in saved}, {'done'})
            self.assertIn('0 open, 2 done', (out / 'BLOCKERS.md').read_text(encoding='utf-8'))
            run = subprocess.run([sys.executable, '-I', str(TOOL), '--mark-done', 'fibers', '--out', str(out)],
                                 capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0)


if __name__ == '__main__':
    unittest.main()
