#!/usr/bin/env python3
"""Tests of tools/d3d_draw_fields.py and tools/d3d_draw_helpers.py: the shapes on functions written here, then two titles
whose generated code is on this machine, one with the predicated-query bit at 1 and one at 2.

    python tools/test_d3d_draw_helpers.py
"""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_draw_fields as fields  # noqa: E402
import d3d_draw_helpers as helpers  # noqa: E402
from d3d_texture_models import folders  # noqa: E402

UPLOAD = ['beq cr6,0x82000100', 'addi r6,r31,700', 'li r5,18688', 'lis r4,-256', 'mr r3,r31', 'bl 0x82000200']
QUERY = ['addi r21,r31,801', 'lbz r10,850(r31)', 'subfic r5,r10,0', 'subfe r5,r5,r5', 'lbzx r10,r21,r10', 'clrlwi r11,r5,31',
         'rlwimi r10,r11,8,23,23']
BINS = ['mflr r12', 'mr r31,r3', 'cmplwi cr6,r4,0', 'li r9,0', 'bne cr6,0x82000100', 'stw r8,900(r31)', 'stw r4,900(r31)',
        'stw r9,904(r31)', 'stw r4,60(r31)', 'stw r9,64(r31)', 'bl 0x82000300', 'lis r11,-16384', 'ori r11,r11,24576',
        'stwu r11,4(r3)', 'lwz r11,900(r31)', 'stwu r11,4(r3)', 'blr']
ROOM = ['lwz r3,48(r31)', 'lwz r11,56(r31)', 'cmplw cr6,r3,r11', 'ble cr6,0x82000100', 'mr r3,r31', 'bl 0x82000300']
BUFFER = ['lwz r11,900(r31)', 'lwz r10,24(r11)', 'lwz r11,0(r11)', 'blr']
PAIRS = [s for k in range(5) for s in (
    'lwz r10,%d(r31)' % (700 + 4 * k), 'lwz r11,%d(r31)' % (600 + 4 * k), 'cmplw cr6,r10,r11', 'beq cr6,0x82000100',
    'cmplwi cr6,r11,0', 'bne cr6,0x82000104')]
LATE = ['rldicr r11,r28,0,1', 'cmpldi cr6,r11,0', 'beq cr6,0x82000100', 'lbz r11,11072(r31)', 'rlwinm. r11,r11,0,0,24',
        'bne 0x82000100', 'rlwinm. r11,r11,0,25,25', 'beq 0x82000104', 'mr r3,r31', 'bl 0x82000400']


def swap(asm, old, new):
    assert old in asm
    return [new if s == old else s for s in asm]


class Fields(unittest.TestCase):
    def test_bool_constants(self):
        self.assertEqual(fields.uploads(UPLOAD), {700})
        for old, new in (('lis r4,-256', 'lis r4,-1'), ('mr r3,r31', 'mr r3,r30'), ('li r5,18688', 'li r5,18432'),
                         ('bl 0x82000200', 'blr')):
            self.assertEqual(fields.uploads(swap(UPLOAD, old, new)), set(), new)

    def test_uploads_by_group(self):
        for register, (_, shift, last) in fields.GROUPS.items():
            asm = swap(swap(UPLOAD, 'li r5,18688', 'li r5,%d' % register), 'lis r4,-256', 'rldicr r4,r29,%d,%d' % (shift, last))
            mask = r'rldicr r4,r\d+,%d,%d$' % (shift, last)
            self.assertEqual(fields.uploads(asm, register, mask), {700})
            self.assertEqual(fields.uploads(asm, register, mask.replace('%d$' % last, '%d$' % (last + 1))), set())
            self.assertEqual(fields.uploads(asm, register + 1, mask), set())

    def test_room(self):
        self.assertEqual(fields.room(ROOM, 48), {56})
        self.assertEqual(fields.room(ROOM, 52), set())
        for old, new in (('mr r3,r31', 'mr r3,r30'), ('ble cr6,0x82000100', 'bge cr6,0x82000100'),
                         ('lwz r11,56(r31)', 'lwz r11,56(r30)')):
            self.assertEqual(fields.room(swap(ROOM, old, new), 48), set(), new)

    def test_index_buffer(self):
        self.assertEqual(fields.index_buffer(BUFFER), {900})
        self.assertEqual(fields.index_buffer(swap(BUFFER, 'lwz r10,24(r11)', 'lwz r10,28(r11)')), set())

    def test_predication(self):
        puts = ['li r9,0', 'stw r9,800(r31)', 'li r8,1', 'stw r8,800(r31)', 'stw r9,804(r31)']
        self.assertEqual(fields.predication(PAIRS + puts), (600, 700, 800))
        self.assertIsNone(fields.predication(PAIRS[6:] + puts))
        self.assertIsNone(fields.predication(swap(PAIRS, 'lwz r11,604(r31)', 'lwz r11,608(r31)') + puts))
        self.assertIsNone(fields.predication(PAIRS + swap(puts, 'li r8,1', 'li r8,2')))

    def test_late_group(self):
        self.assertEqual(helpers.late_of(LATE), 11072)
        for i in range(len(LATE)):
            self.assertEqual(helpers.late_of(LATE[:i] + ['nop'] + LATE[i + 1:]), 0, LATE[i])
        self.assertEqual(helpers.handler_of('DrawIndexed', 11072), 'DrawIndexedWith<11072>')
        self.assertEqual(helpers.handler_of('DrawVertices', 0), 'DrawVerticesOrOriginal')

    def test_ids(self):
        self.assertEqual(fields.ids(QUERY, 850), {801})
        self.assertEqual(fields.ids(QUERY, 851), set())
        self.assertEqual(fields.ids(QUERY[:-1], 850), set())
        self.assertEqual(fields.ids(swap(QUERY, 'addi r21,r31,801', 'addi r21,r30,801'), 850), set())
        self.assertEqual(fields.ids(QUERY[:2] + ['li r10,0'] + QUERY[2:], 850), set())
        self.assertEqual(fields.ids(['addi r21,r31,9'] + QUERY, 850), set())

    def test_words(self):
        self.assertEqual(fields.words(QUERY), {(801, 850, None, None)})
        flagged = QUERY[:2] + ['lbz r9,840(r31)', 'clrlwi. r9,r9,31'] + QUERY[2:]
        self.assertEqual(fields.words(flagged), {(801, 850, 840, 1)})
        self.assertEqual(fields.words(swap(flagged, 'clrlwi. r9,r9,31', 'rlwinm. r9,r9,0,29,29')), {(801, 850, 840, 4)})
        self.assertEqual(fields.words(swap(flagged, 'lbz r9,840(r31)', 'lbz r9,840(r30)')), {(801, 850, None, None)})
        plain = ['lbz r11,850(r31)', 'lbz r10,840(r31)', 'add r9,r11,r31', 'addic r8,r11,-1', 'clrlwi. r10,r10,31',
                 'lbz r10,801(r9)', 'subfe r11,r8,r11', 'rlwimi r10,r11,8,23,23']
        self.assertEqual(fields.words(plain), {(801, 850, 840, 1)})
        self.assertEqual(fields.words(plain[:-1]), set())
        self.assertEqual(fields.words(swap(plain, 'add r9,r11,r31', 'add r9,r11,r30')), set())

    def test_draws_placed_apart(self):
        self.assertEqual(fields.read({'sub_1': BINS}, {}, {'sub_1': BINS, 'sub_2': QUERY})['tiling_pending[1]'][0], 850)
        self.assertNotIn('tiling_pending[1]', fields.read({'sub_1': BINS}, {}))

    def test_bins(self):
        self.assertEqual(fields.bins(BINS), (900, 60))
        self.assertIsNone(fields.bins(swap(BINS, 'stw r9,64(r31)', 'stw r9,68(r31)')))
        self.assertIsNone(fields.bins(swap(BINS, 'lwz r11,900(r31)', 'lwz r11,908(r31)')))
        self.assertIsNone(fields.bins(BINS + ['bl 0x82000300']))

    def test_functions_that_disagree(self):
        other = swap(UPLOAD, 'addi r6,r31,700', 'addi r6,r31,704')
        self.assertEqual(fields.read({'sub_1': UPLOAD, 'sub_2': UPLOAD}, {})['bool_constants[0]'][0], 700)
        self.assertNotIn('bool_constants[0]', fields.read({'sub_1': UPLOAD, 'sub_2': other}, {}))
        self.assertEqual(fields.read({'sub_1': QUERY}, {'tiling_pending[1]': 850})['tiling_pending[0]'][0], 800)
        self.assertEqual(fields.read({'sub_1': QUERY}, {})['tiling_pending[0]'][0], 800)


class QueryBit(unittest.TestCase):
    # tiling_flags, query_mask, the pending ids' offset and that of the byte that says which, as read by hand in the draws.
    WANTED = {'codbo': (10940, 1, 12298, 12363), 'svr2009': (10940, 1, 12122, 12187), 'farcry3': (11068, 1, 12498, 12563),
              'nfsmw': (10432, 4, 12234, 12299), 'fable2': (10940, 1, 12122, 12187)}

    def test_layouts(self):
        for title, wanted in self.WANTED.items():
            v = helpers.values_of(title)
            self.assertEqual((v['tiling_flags'], v['query_mask'], v['tiling_pending[0]'] + 1, v['tiling_pending[1]']), wanted)


class Arguments(unittest.TestCase):
    def test_argument_read(self):
        for asm, wanted in ((['mr r15,r5', 'li r5,1'], True), (['li r5,1', 'mr r15,r5'], False), (['mr r15,r4'], False),
                            (['stw r5,84(r1)'], True), (['cmplwi cr6,r5,0'], True), (['lwz r5,8(r5)'], True),
                            (['lwz r5,8(r3)'], False), (['mr r15,r15'], False), (['add r5,r4,r5'], True)):
            self.assertEqual(helpers.argument_read(asm, 'r5'), wanted, asm)

    def test_mirrors_edge(self):
        found = folders('mirrorsedge')
        if not found:
            self.skipTest('no generated code of this title on this machine')
        _, _, refused = helpers.read(helpers.title_bodies('mirrorsedge', found[0].name), helpers.values_of('mirrorsedge'))
        self.assertIn('its r5 is not read: the native writes it to register 0x2102', [why for _, why in refused])


class OpenedTitles(unittest.TestCase):
    # The functions taken in the titles whose draws' fields were read later, and the byte of the late group.
    WANTED = {'codbo': ({0x824A40C8: 'DrawIndexed', 0x824A3CD8: 'DrawVertices', 0x824BDB70: 'SetPredication'}, 0),
              'svr2009': ({0x825A4340: 'DrawIndexed', 0x8225E518: 'SetPredication'}, 0),
              'farcry3': ({0x8366AC90: 'DrawIndexed', 0x8366A878: 'DrawVertices', 0x836697E0: 'SetPredication'}, 11072),
              'fable2': ({0x8221E0F0: 'DrawIndexed', 0x8221C518: 'DrawVertices', 0x822655B0: 'SetPredication'}, 0),
              'nfsmw': ({}, 0)}

    def test_titles(self):
        ran = 0
        for title, (wanted, late) in self.WANTED.items():
            for generated in folders(title):
                ran += 1
                bodies = helpers.title_bodies(title, generated.name)
                taken, got, _ = helpers.read(bodies, helpers.values_of(title))
                self.assertEqual({a: kind for a, (kind, _) in taken.items()}, wanted, title)
                self.assertEqual('flush_late' in got, bool(late), title)
                for name, asm in bodies.items():
                    if wanted.get(int(name[-8:], 16), 'SetPredication') != 'SetPredication':
                        self.assertEqual(helpers.late_of(asm), late, name)
        if not ran:
            self.skipTest('no generated code of these titles on this machine')


class Titles(unittest.TestCase):
    # (functions by kind, make_room, flush_shaders, the primitive table), as read by hand in the draws' code.
    WANTED = {
        'crackdown': ({'DrawIndexed': 0x826B9FF8, 'DrawVertices': 0x826B9C08, 'SetPredication': 0x826BD300}, 0x826BB408,
                      0x826C6C48, 0x82088398),
        'simpsons': ({'DrawIndexed': 0x8244D360, 'DrawVertices': 0x8244CF78, 'SetPredication': 0x82467450}, 0x82457CC8,
                     0x8245FA00, 0x821D3D30)}

    def test_titles(self):
        ran = 0
        for title, (wanted, room, shaders, table) in self.WANTED.items():
            for generated in folders(title):
                ran += 1
                bodies, values = helpers.title_bodies(title, generated.name), helpers.values_of(title)
                taken, got, _ = helpers.read(bodies, values)
                self.assertEqual({kind: a for a, (kind, _) in taken.items()}, wanted)
                self.assertEqual((got['make_room'], got['flush_shaders'], got['primitive_table']), (room, shaders, table))
                self.assertEqual(set(got), set(helpers.SLOTS) - {'flush_late'} | {'primitive_table'})
                self.assertEqual(len(helpers.lines_for(got)), 9)
                read = fields.read(bodies, values)
                for field in fields.FIELDS:
                    self.assertEqual(read[field][0], values[field], field)
                self.changed(title, bodies, values, wanted)
        if not ran:
            self.skipTest('no generated code of these titles on this machine')

    def changed(self, title, bodies, values, wanted):
        """One instruction changed, a field unread or the other titles' bit: the function is refused."""
        for kind, address in wanted.items():
            asm = next(a for n, a in bodies.items() if int(n[-8:], 16) == address)
            shape = helpers.read_one(address, asm, values)[3]
            self.assertIn(shape, helpers.SHAPES[kind])
            for i in range(8, len(asm) - 8, 7):
                other = asm[:i] + ['nop'] + asm[i + 1:]
                try:
                    got = helpers.read_one(address, other, values)
                except helpers.Refused:
                    continue
                self.assertTrue(got is None or got[3] not in helpers.SHAPES[got[0]], '%s %d' % (kind, i))
            with self.assertRaises(helpers.Refused):
                helpers.read_one(address, asm, {f: v for f, v in values.items() if f != 'tiling_flags'})
            if kind != 'SetPredication':
                moved = helpers.read_one(address, asm, dict(values, query_mask=3 - values['query_mask']))
                self.assertNotIn(moved[3], helpers.SHAPES[kind], '%s: the other bit' % title)


if __name__ == '__main__':
    unittest.main()
