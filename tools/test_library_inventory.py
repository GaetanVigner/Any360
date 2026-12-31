"""Tests for tools/library_inventory.py on made-up generated code: the identity rule (relink fields masked, imports
kept), the matched step, its copy-count filter and its range rule, the second pass over the other titles, the names that
do not travel (GetProcessHeap and __pctype_func, one body), the name merge and the rank.

    python -I tools/test_library_inventory.py
"""
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import library_inventory as li  # noqa: E402


def function(address, body, calls=()):
    """One generated function: its instructions as comments, then a call line per callee."""
    lines = [f'PPC_FUNC_IMPL(__imp__sub_{address:08X}) {{']
    lines += [f'\t// {text}' for text in body]
    lines += [f'\t__imp__{c}(ctx, base);' if isinstance(c, str) else f'\tsub_{c:08X}(ctx, base);' for c in calls]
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


GETTER = ['lis r11,-32043', 'lwz r3,30016(r11)', 'blr']  # Sonic 0x82536FC0: a global returned
WRAPPER = ['mflr r12', 'stw r12,-8(r1)', 'stwu r1,-96(r1)', 'li r4,0', 'bl 0x82aea8ac', 'cmpwi r3,0', 'blt 0x826fd164',
           'li r3,1', 'b 0x826fd16c', 'bl 0x82537d60', 'li r3,0', 'addi r1,r1,96', 'lwz r12,-8(r1)', 'mtlr r12', 'blr']


class Names(unittest.TestCase):
    """What a name given to one title's function says of another title's."""
    XAPI, CRT = (0x82530000, 0x82540000, 'XAPI', ''), (0x82420000, 0x82430000, 'CRT', '')

    def named(self, titles, given, ranges=None):
        """(title, address) -> name after the build and the split; titles: {title: [(address, body, calls)]}."""
        with tempfile.TemporaryDirectory() as tmp:
            scans = {t: scan(tmp, t, functions) for t, functions in titles.items()}
        entries = li.build(scans, list(titles), {t: (ranges or {}).get(t, [self.XAPI, self.CRT]) for t in titles}, {},
                           {})
        counts = li.figures(scans, {})
        self.entries = li.merge_named([p for e in entries for p in li.split_names(e, given, {}, counts)])
        return {(t, int(a, 16)): e['name'] for e in self.entries for t, v in e['titles'].items() for a in v}

    def test_getter_of_a_global(self):
        """GetProcessHeap (Forza Motorsport 2 0x824117B8) and __pctype_func (0x82424BF0) are one body: Sonic's getter
        takes neither name, and each keeps its own."""
        caller = ['li r4,0', 'bl 0x82536fc0', 'blr']
        names = self.named({'forza2': [(0x824117B8, GETTER, []), (0x82424BF0, GETTER, [])],
                            'sonic06': [(0x82536FC0, GETTER, []), (0x82530000, caller, [0x82536FC0])]},
                           {('forza2', 0x824117B8): 'GetProcessHeap', ('forza2', 0x82424BF0): '__pctype_func'},
                           {'forza2': [(0x82410000, 0x82420000, 'XAPI', ''), self.CRT]})
        self.assertEqual(names[('sonic06', 0x82536FC0)], '')
        self.assertEqual(names[('forza2', 0x824117B8)], 'GetProcessHeap')
        self.assertEqual(names[('forza2', 0x82424BF0)], '__pctype_func')
        sonic = next(e for e in self.entries if e['titles'].get('sonic06') == ['0x82536FC0'])
        self.assertEqual((sonic['generic'], sonic['sites']), (True, {'sonic06': 1}))

    def test_one_name_alone_does_not_travel_either(self):
        names = self.named({'forza2': [(0x82424BF0, GETTER, [])], 'sonic06': [(0x82421000, GETTER, [])]},
                           {('forza2', 0x82424BF0): '__pctype_func'})
        self.assertEqual(names, {('forza2', 0x82424BF0): '__pctype_func', ('sonic06', 0x82421000): ''})

    def test_long_body_travels(self):
        names = self.named({'a': [(0x82530000, body(20, 1), [])], 'b': [(0x82531000, body(20, 1), [])]},
                           {('a', 0x82530000): 'f'})
        self.assertEqual(names[('b', 0x82531000)], 'f')
        self.assertEqual(len(self.entries), 1)

    def test_second_proofs_of_a_short_body(self):
        short = ['li r4,0', 'b 0x82531000']
        real = [(0x82530000, short, [0x82531000]), (0x82531000, body(20, 1), [])]
        given = {('a', 0x82530000): 'f'}
        self.assertEqual(self.named({'a': real, 'b': real}, given)[('b', 0x82530000)], 'f', 'a callee of its own')
        thunk = [(0x82530000, short, ['NtClose'])]
        self.assertEqual(self.named({'a': thunk, 'b': thunk}, given)[('b', 0x82530000)], 'f', 'an import')
        field = ['lwz r3,10548(r3)', 'blr']
        one = [(0x82530000, field, [])]
        two = one + [(0x82530100, field, [])]
        self.assertEqual(self.named({'a': one, 'b': one, 'c': one}, given)[('c', 0x82530000)], 'f', 'one copy each')
        self.assertEqual(self.named({'a': one, 'b': one}, given)[('b', 0x82530000)], '', 'too few titles')
        self.assertEqual(self.named({'a': one, 'b': one, 'c': two}, given)[('b', 0x82530000)], '', 'two copies in one')

    def test_imports_tell_long_bodies_apart(self):
        """SetEvent and ReleaseMutex: 15 instructions, one masked body, another import."""
        def title(at, imported):
            return (at, WRAPPER, [imported, 0x82537D60])
        names = self.named({'a': [title(0x82530000, 'NtSetEvent'), title(0x82530100, 'NtReleaseMutant')],
                            'b': [title(0x82531000, 'NtReleaseMutant'), title(0x82531100, 'NtSetEvent')]},
                           {('a', 0x82530000): 'SetEvent', ('a', 0x82530100): 'ReleaseMutex'})
        self.assertEqual((names[('b', 0x82531000)], names[('b', 0x82531100)]), ('ReleaseMutex', 'SetEvent'))

    def test_import_through_its_thunk(self):
        functions = {1: (15, 'h', (2,), False, 15), 2: (0, 't', ('NtSetEvent',), False, 0),
                     3: (15, 'h', ('NtSetEvent', '__savegprlr_29'), False, 15)}
        self.assertEqual(li.keys(functions)[1], li.keys(functions)[3])

    def test_two_names_on_one_long_body(self):
        """sscanf and sscanf_s: what differs is the callee's address, so a copy without a name of its own has none."""
        f = [(0x82530000, body(20, 1), []), (0x82530100, body(20, 1), [])]
        names = self.named({'a': f, 'b': f[:1]}, {('a', 0x82530000): 'sscanf', ('a', 0x82530100): 'sscanf_s'})
        self.assertEqual(names, {('a', 0x82530000): 'sscanf', ('a', 0x82530100): 'sscanf_s', ('b', 0x82530000): ''})


class Ranges(unittest.TestCase):
    """Matches in a title that has no range of the library."""

    def matched(self, category, ranged_titles):
        with tempfile.TemporaryDirectory() as tmp:
            scans = {t: scan(tmp, t, [(0x82500000, body(20, 1), [])]) for t in ('sonic06', *ranged_titles)}
        r = [(0x82500000, 0x82600000, category, '')]
        self.left_out = li.defaultdict(list)
        out = li.build(scans, ['sonic06'], {t: r for t in ranged_titles}, {}, {}, self.left_out)
        return [e['id'] for e in out if 'sonic06' in e['titles']]

    def test_middleware_needs_a_range(self):
        self.assertEqual(self.matched('SpeedTree', ['a']), [])
        self.assertEqual(self.left_out, {('sonic06', 'SpeedTree'): [0x82500000]}, 'reported')
        self.assertEqual(self.matched('Havok', ['a', 'b', 'c']), [])

    def test_xdk_library_ranged_in_three_titles(self):
        self.assertEqual(self.matched('Xbox Live and voice (XOnline, XHV)', ['a', 'b']), [])
        self.assertEqual(len(self.matched('Xbox Live and voice (XOnline, XHV)', ['a', 'b', 'c'])), 1)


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


class Ids(unittest.TestCase):
    def test_entry_read_back_and_split(self):
        """Without --refresh a merged entry is split again: the copies with no name do not keep the name's id."""
        e = {'id': 'd3d:f', 'name': 'f', 'library': 'D3D runtime', 'generic': True, 'variants': ['d3d:1', 'd3d:2'],
             'versions': {}, 'instructions': 14, 'titles': {'a': ['0x82000000'], 'b': ['0x82100000']}, 'where': {},
             'sites': {}, 'measured': {}}
        given = {('a', 0x82000000): 'f'}
        once = li.merge_named(li.split_names(e, given, {}))
        self.assertEqual(sorted((x['id'], x['name']) for x in once), [('d3d:f', 'f'), ('d3d:f:unnamed', '')])
        again = li.merge_named([p for x in once for p in li.split_names(x, given, {})])
        self.assertEqual(sorted(x['id'] for x in again), ['d3d:f', 'd3d:f:unnamed'])
        lost = li.merge_named([p for x in again for p in li.split_names(x, {}, {})])
        self.assertEqual([(x['id'], x['titles']) for x in lost],
                         [('d3d:f:unnamed', {'a': ['0x82000000'], 'b': ['0x82100000']})])

    def test_database_ids_are_unique(self):
        for path in sorted(li.LIBS.glob('*.json')):
            if path.name == 'index.json':
                continue
            seen = Counter(e['id'] for e in li.load(path)['functions'])
            self.assertEqual([i for i, n in seen.items() if n > 1], [], path.name)


if __name__ == '__main__':
    unittest.main()
