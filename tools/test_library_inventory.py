"""Tests for tools/library_inventory.py on made-up generated code: the identity rule (relink fields masked), the matched
step and its copy-count filter, the second pass over the other titles, the name merge and the rank.

    python -I tools/test_library_inventory.py
"""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import library_inventory as li  # noqa: E402


def function(address, body, calls=()):
    """One generated function: its instructions as comments, then a call line per callee."""
    lines = [f'PPC_FUNC_IMPL(__imp__sub_{address:08X}) {{']
    lines += [f'\t// {text}' for text in body]
    lines += [f'\tsub_{c:08X}(ctx, base);' for c in calls]
    lines.append('}')
    return '\n'.join(lines) + '\n'


def body(n, tag, target=0x82000000):
    """n instructions ending in blr; tag sets one immediate so that two bodies differ; target is a relinked address."""
    out = [f'lis r11,{target >> 16}', f'addi r3,r11,{target & 0x7FFF}', f'li r4,{tag}', f'bl 0x{target:08X}']
    out += [f'addi r5,r5,{i}' for i in range(n - len(out) - 1)]
    return out + ['blr']


def scan(tmp, name, functions):
    path = Path(tmp) / f'{name}_recomp.0.cpp'
    path.write_text(''.join(function(a, b, c) for a, b, c in functions), encoding='utf-8')
    found, sites = li.scan_files([path])
    return {'functions': found, 'sites': dict(sites), 'keys': li.keys(found)}


class Identity(unittest.TestCase):
    def test_relink_fields_masked(self):
        a = li.masked_body(body(20, 1, 0x82100000), 0x82500000)
        b = li.masked_body(body(20, 1, 0x82345678), 0x82600000)
        self.assertEqual(a, b)
        self.assertNotEqual(a, li.masked_body(body(20, 2), 0x82500000))

    def test_cut_after_last_return(self):
        self.assertEqual(li.masked_body(['li r3,0', 'blr', 'nop', 'nop'], 0x82000000), ['li r3,0', 'blr'])

    def test_short_function_keyed_by_callees(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = scan(tmp, 't', [(0x82000000, body(6, 1), [0x82001000]), (0x82000100, body(6, 1), [0x82002000]),
                                (0x82001000, body(20, 7), []), (0x82002000, body(20, 8), [])])
        self.assertNotEqual(s['keys'][0x82000000], s['keys'][0x82000100])
        self.assertEqual(s['sites'][0x82001000], 1)


class Build(unittest.TestCase):
    """Title a is populated; b and c range the CRT at 0x82800000-0x82900000."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        crt = [(0x82800000, body(20, 1), []), (0x82800100, body(20, 2), []), (0x82800200, body(20, 3), [])]
        self.scans = {
            'a': scan(self.tmp.name, 'a', [
                (0x82100000, body(20, 1), []),                                   # matched: one copy
                *[(0x82200000 + 0x100 * i, body(20, 2), []) for i in range(5)],  # generic: five copies
                (0x82300000, body(20, 9), []),                                   # the title's own code
                (0x82800000, body(20, 3), []),                                   # ranged
            ]),
            'b': scan(self.tmp.name, 'b', crt),
            'c': scan(self.tmp.name, 'c', crt + [(0x82400000, body(20, 3), [])]),
        }
        crt_range = [(0x82800000, 0x82900000, 'CRT', '2.0')]
        self.ranges = {'a': crt_range, 'b': crt_range, 'c': crt_range}

    def tearDown(self):
        self.tmp.cleanup()

    def build(self, profiles=None):
        return li.build(self.scans, ['a'], self.ranges, profiles or {}, {'a': []})

    def by_address(self, entries, title):
        return {a: e for e in entries for a in e['titles'].get(title, [])}

    def test_matched_and_generic(self):
        entries = self.build()
        a = self.by_address(entries, 'a')
        self.assertEqual(a['0x82100000']['where'], {'a': 'matched'})
        self.assertEqual(sorted(a['0x82100000']['titles']), ['a', 'b', 'c'])
        self.assertNotIn('0x82200000', a, 'code repeated more than MATCH_COPIES times outside the ranges is generic')
        self.assertNotIn('0x82300000', a)
        self.assertEqual(a['0x82800000']['versions'], {'a': '2.0', 'b': '2.0', 'c': '2.0'})

    def test_second_pass_other_titles(self):
        a = self.by_address(self.build(), 'a')
        self.assertEqual(a['0x82800000']['titles']['c'], ['0x82400000', '0x82800200'])
        self.assertEqual(a['0x82800000']['where'], {'c': 'matched'})
        self.assertNotIn('0x82800100', {x for e in self.build() for x in e['titles'].get('b', [])},
                         'an entry only the populated title\'s generic code would make is not made')

    def test_copy_limit(self):
        self.scans['a'] = scan(self.tmp.name, 'a2', [(0x82200000 + 0x100 * i, body(20, 2), [])
                                                     for i in range(li.MATCH_COPIES)])
        a = self.by_address(self.build(), 'a')
        self.assertEqual(len({a[k]['id'] for k in a}), 1)
        self.assertEqual(len(a), li.MATCH_COPIES)

    def test_rank_measured_first(self):
        entries = self.build({'a': {0x82800000: {'ms': 2.0, 'calls': 10.0}}})
        rows = li.ranking('a', entries)
        self.assertEqual(rows[0]['titles']['a'], ['0x82800000'])
        self.assertEqual(rows[0]['measured'], {'a': {'ms': 2.0, 'calls': 10.0}})


    def test_queue(self):
        entries = self.build({'a': {0x82800000: {'ms': 2.0, 'calls': 10.0}}})
        for e in entries:
            e['status'] = 'native' if '0x82100000' in e['titles'].get('a', []) else 'not ported'
        text = li.queue('a', entries)
        self.assertIn('| CRT | 2 | 2 | 2 | 1 | 1 | 0 | 0 | 0 | 2.0 |', text)
        self.assertIn('- CRT: b 2, c 2', text)
        self.assertIn('| 1 | CRT | crt:', text)
        self.assertNotIn('| 2 | CRT', text, 'a ported function is not queued')


class MergeNamed(unittest.TestCase):
    def test_same_name_one_entry(self):
        e1 = {'id': 'crt:1', 'name': 'memcpy', 'library': 'CRT', 'versions': {}, 'instructions': 20,
              'titles': {'a': ['0x82000000']}, 'where': {}, 'sites': {'a': 3}, 'measured': {}}
        e2 = dict(e1, id='crt:2', instructions=30, titles={'b': ['0x82100000']}, sites={'b': 2})
        e3 = dict(e1, id='crt:3', name='')
        out = li.merge_named([e1, e2, e3])
        self.assertEqual(len(out), 2)
        m = next(e for e in out if e['name'])
        self.assertEqual(m['id'], 'crt:memcpy')
        self.assertEqual(m['variants'], ['crt:1', 'crt:2'])
        self.assertEqual(m['titles'], {'a': ['0x82000000'], 'b': ['0x82100000']})
        self.assertEqual((m['instructions'], m['sites']), (30, {'a': 3, 'b': 2}))


if __name__ == '__main__':
    unittest.main()
