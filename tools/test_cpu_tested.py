#!/usr/bin/env python3
"""tools/cpu_tested.py (the "translated" state's rule) and tools/ppc_encodings.py (the naming of a word) on made-up
inputs, and the database's state against the rule where the reference SDK's sources are on the machine.

  python -I tools/test_cpu_tested.py"""
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import cpu_tested  # noqa: E402
import ppc_encodings  # noqa: E402

TABLE = r'''
#define PPC_OPCODE_PPC 1
#define PPC_OPCODE_403 0x400
#define PPC PPC_OPCODE_PPC
#define PPC403 PPC_OPCODE_403
#define OP(x) ((((unsigned long)(x)) & 0x3f) << 26)
#define X(op, xop) (OP (op) | ((((unsigned long)(xop)) & 0x3ff) << 1))
#define XRC(op, xop, rc) (X ((op), (xop)) | ((rc) & 1))
#define X_MASK XRC (0x3f, 0x3ff, 1)
   #define RB_MASK (0x1f << 11)
#define XRB_MASK (X_MASK | RB_MASK)
const struct powerpc_opcode powerpc_opcodes[] = {
{ "mr",      XRC(31,444,0), X_MASK,	PPC,		{ RA, RS, RBS }, PPC_INST_MR },
{ "or",      XRC(31,444,0), X_MASK,	PPC,		{ RA, RS, RB }, PPC_INST_OR },
{ "or.",     XRC(31,444,1), X_MASK,	PPC,		{ RA, RS, RB }, PPC_INST_OR },
{ "old",     X(31,26), XRB_MASK,	PPC403,		{ RA, RS }, PPC_INST_OLD },
};
'''


class Encodings(unittest.TestCase):
    def setUp(self):
        folder = ROOT / 'out' / 'test_cpu_tested'
        (folder / 'thirdparty' / 'disasm').mkdir(parents=True, exist_ok=True)
        (folder / 'thirdparty' / 'disasm' / 'ppc-dis.c').write_text(TABLE, encoding='utf-8')
        self.rows = ppc_encodings.load(folder)

    def name(self, word, processor=1):
        row = ppc_encodings.find(self.rows, word, processor)
        return row and row.mnemonic

    def test_rows(self):
        self.assertEqual([(r.mnemonic, r.opcode, r.mask, r.flags) for r in self.rows[2:]],
                         [('or.', 0x7C000379, 0xFC0007FF, 1), ('old', 0x7C000034, 0xFC00FFFF, 0x400)])

    def test_first_valid_row_names_the_word(self):
        self.assertEqual(self.name(0x7C862378), 'mr')
        self.assertEqual(self.name(0x7C832B78), 'or')
        self.assertEqual(self.name(0x7C862379), 'or.')

    def test_a_row_no_word_is_named_by(self):
        copy = ppc_encodings.Row('late', *(getattr(self.rows[1], s) for s in ('opcode', 'mask', 'flags', 'operands')),
                                 'PPC_INST_LATE')
        ids = {r.id for r in self.rows} | {copy.id}
        found = cpu_tested.shadowed(self.rows + [copy], ids, 1)
        self.assertEqual(found.get('PPC_INST_LATE'), 'PPC_INST_MR' if found.get('PPC_INST_OR') else 'PPC_INST_OR')

    def test_loads_of_their_own_base(self):
        self.assertTrue(cpu_tested.loads_base(46 << 26 | 25 << 21 | 27 << 16))
        self.assertFalse(cpu_tested.loads_base(46 << 26 | 25 << 21 | 4 << 16))
        lswi = 31 << 26 | 30 << 21 | 597 << 1
        self.assertTrue(cpu_tested.loads_base(lswi | 31 << 16 | 12 << 11))
        self.assertFalse(cpu_tested.loads_base(lswi | 4 << 16 | 12 << 11))
        self.assertFalse(cpu_tested.loads_base(lswi | 12 << 11))

    def test_another_processors_row_names_nothing(self):
        self.assertIsNone(self.name(0x7C000034))
        self.assertEqual(self.name(0x7C000034, 0x401), 'old')

    def test_branch_hints(self):
        plus, minus = ppc_encodings.INVALID['BDP'], ppc_encodings.INVALID['BDM']
        for bo, is_plus, is_minus in ((12, 0, 0), (14, 0, 1), (15, 1, 0), (24, 0, 1), (25, 1, 0), (16, 0, 0)):
            self.assertEqual((not plus(bo << 21), not minus(bo << 21)), (bool(is_plus), bool(is_minus)), bo)


class Rule(unittest.TestCase):
    def test_only_checked_cases_count(self):
        cases = '# add\nadd 7C642A14 4E800020\nimport 20000 xam 1\n@20100 00000001\nunchecked 7C642A15\n'
        self.assertEqual(cpu_tested.case_words(cases, 'ANY360_CPU_TRANSLATED(&isa::add), x'), {0x7C642A14, 0x4E800020})

    def test_differences(self):
        table = json.dumps({'expected': [{'ids': ['c']}], 'differs': [{'ids': ['a']}], 'unknown': [{'ids': ['b', 'c']}]})
        self.assertEqual(cpu_tested.differences(table, {'a': 1, 'a.': 2, 'b': 3, 'c': 4}), ({'a', 'a.'}, {'b', 'c'}))
        with self.assertRaises(SystemExit):
            cpu_tested.differences(table, {'a': 1, 'b': 3})

    def test_referenced_words(self):
        with_rexglue = {'rexglue': ['ctx.r3.u64 = 0;']}
        rows = [('vslb', 1, [], with_rexglue), ('vslb128', 2, [], with_rexglue), ('vcmpequb.', 3, [], with_rexglue),
                ('vperm', 4, [], with_rexglue), ('lvewx128', 5, [], with_rexglue), ('lvsl', 6, [], with_rexglue),
                ('addo', 7, [], {'rexglue': None})]
        text = '      {"vslb", Each(8)},\n      {"vcmpequb", Compare(8)},\n// {"vperm"'
        self.assertEqual(cpu_tested.referenced_words(rows, text), {1, 2, 3, 5, 7})

    def test_bench_rows(self):
        text = '  call   | original |\n  fadd (chain)   |     0.748 |   0.5\n  fneg (independent, kept)  |  0.3 |  0.2\n'
        self.assertEqual(cpu_tested.BENCH_ROW.findall(text), ['fadd', 'fneg'])

    def test_bench_rows_with_medians(self):
        text = ('  instruction | ReXGlue | Any360 | hand | speed\n'
                '  fadd (one)             |    0.748 (0.750) |    0.700 (0.710) |                - |   1.07x\n'
                '  vslb (one)             |                - |    0.300 (0.310) |                - |   0.00x\n')
        self.assertEqual(cpu_tested.BENCH_ROW.findall(text), ['fadd', 'vslb'])


def flow_line(name, condition='-', any360='0.100 (-0.100)'):
    return f'  {name:<20} {condition:<12} |    2.274 |   0.095 (-0.069) | {any360:>16} |                - | 0 / 0, -, -\n'


class FlowRows(unittest.TestCase):
    def test_rows(self):
        text = ('  instruction          branch       |    empty |          ReXGlue |           Any360 |             hand | x\n'
                + flow_line('b') + flow_line('bl (and the return)') + flow_line('beq-', 'never taken')
                + flow_line('bne+', 'random', '-0.020 (-0.137)') + flow_line('bctr (table of 8)', 'case 0')
                + flow_line('twllei', 'not taken') + flow_line('mftb (processor)') + flow_line('mfmsr (reservation)')
                + flow_line('blrl', any360='-') + '  bctrl                -            | not measured: time cap\n'
                + 'FAILED beq, random, form 0: x\n')
        self.assertEqual(cpu_tested.FLOW_ROW.findall(text),
                         ['b', 'bl', 'beq-', 'bne+', 'bctr', 'twllei', 'mftb', 'mfmsr'])

    def test_a_flow_row_counts_for_its_own_name_only(self):
        form = {'bne': 'bc', 'bnectr': 'bcctr', 'twllei': 'twi', 'li': 'addi'}
        for flow, has, lacks in (({'twi'}, ['twi'], ['twllei']),
                                 ({'bc', 'bcctr'}, ['bc', 'bcctr'], ['bne', 'bnectr']),
                                 ({'bne'}, ['bne'], ['bc', 'bnectr'])):
            self.assertEqual([cpu_tested.has_bench(i, form, set(), flow) for i in has + lacks],
                             [True] * len(has) + [False] * len(lacks), flow)
        self.assertTrue(cpu_tested.has_bench('li', form, {'addi'}, set()))

    def test_flow_rows_of_the_reference_table(self):
        sdk = reference_sdk()
        if not sdk:
            self.skipTest('no reference SDK sources')
        folder = ROOT / 'out' / 'test_cpu_tested' / 'flow'
        (folder / 'step').mkdir(parents=True, exist_ok=True)
        names = ('bc', 'bclr', 'bcctr', 'bcctrl', 'bclrl', 'tdi', 'twi', 'beq', 'bne')
        (folder / 'step' / 'cpu_flow_bench_run1.txt').write_text(''.join(map(flow_line, names)), encoding='utf-8')
        saved, cpu_tested.BENCHES = cpu_tested.BENCHES, folder
        try:
            missing = cpu_tested.lacks(sdk)
        finally:
            cpu_tested.BENCHES = saved
        ids, _ = cpu_tested.coverage.sdk_instructions(sdk)
        for name in ('twi', 'beq-', 'bne-'):
            self.assertNotIn('bench', missing[ids[name]], name)
        for name in ('bnectr', 'bctr', 'bctrl', 'blr', 'blrl', 'blt-', 'beqlr', 'bnelr', 'tdllei', 'tdlgei', 'twllei', 'twlgei'):
            self.assertIn('bench', missing[ids[name]], name)


class Renamed(unittest.TestCase):
    def test_a_mnemonic_no_word_is_named_by(self):
        sdk = reference_sdk()
        if not sdk:
            self.skipTest('no reference SDK sources')
        ids = cpu_tested.coverage.sdk_instructions(sdk)[0]
        names = {ident: name.rstrip('.') for name, ident in ids.items()}
        out = cpu_tested.renamed(cpu_tested.alias_rows(sdk), cpu_tested.ppc_encodings.load(sdk),
                                 cpu_tested.ppc_encodings.dialect(sdk), cpu_tested.xenon_isa.load(sdk))
        out = {names[i]: sorted(names[t] for t in targets) for i, targets in out.items()}
        self.assertEqual((out['sub'], out['cmp']), (['subf'], ['cmpd', 'cmpw']))
        self.assertNotIn('subf', out)
        self.assertNotIn('rotld', out)
        missing = cpu_tested.lacks(sdk)
        self.assertEqual(missing[ids['cmpl']], ())


class Aliases(unittest.TestCase):
    def setUp(self):
        sdk = reference_sdk()
        if not sdk:
            self.skipTest('no reference SDK sources')
        self.ids = cpu_tested.coverage.sdk_instructions(sdk)[0]
        self.rows = cpu_tested.alias_rows(sdk)
        self.words = {row['name']: row['word'] for row in cpu_tested.flow_bench.rows()}

    def timed_as(self, *timed):
        out = cpu_tested.timed_as(self.rows, self.ids, {self.ids[name] for name in timed}, self.words)
        names = {ident: name for name, ident in self.ids.items()}
        return {names[ident]: row for ident, row in out.items()}

    def test_an_alias_takes_the_row_of_its_own_code(self):
        out = self.timed_as('twge', 'mftb')
        self.assertEqual((out.get('tge'), out.get('mftbl')), ('twge', 'mftb'))

    def test_the_decoded_instruction_is_not_enough(self):
        out = self.timed_as('tw', 'td', 'mftb')
        for name in ('tge', 'tdlng', 'mftbu'):
            self.assertNotIn(name, out)

    def test_a_branch_takes_the_row_of_its_own_condition(self):
        out = self.timed_as('b', 'beq', 'beql', 'beqlr')
        self.assertEqual([out.get(n) for n in ('ba', 'beqa', 'beqla', 'beqr')], ['b', 'beq', 'beql', 'beqlr'])
        for name in ('bnela', 'bltl', 'bla', 'beqlrl', 'btl', 'bcl', 'bcr'):
            self.assertNotIn(name, out)

    def test_sampled_words_of_a_branch_alias_run_its_rows_code(self):
        out = self.timed_as(*(name for name in self.words if name in self.ids))
        rows = {}
        for row in self.rows:
            rows.setdefault(row.id, row)
        names = [n for n in out if n.startswith('b')]
        self.assertGreater(len(names), 40)
        for name in names:
            code = cpu_tested.statements(cpu_tested.shape(self.words[out[name]])[0])
            words = cpu_tested.xenon_isa.samples(rows[self.ids[name]])
            for word in words:
                self.assertEqual(cpu_tested.statements(cpu_tested.shape(word)[0]), code, f'{name} {word:08X}')

    def test_an_id_with_several_codes_takes_no_row(self):
        out = self.timed_as(*(name for name in self.words if name in self.ids and name.startswith(('tw', 'td'))))
        for name in ('t', 'ti'):
            self.assertNotIn(name, out)
        self.assertEqual((out['teq'], out['tdlng']), ('tweq', 'tdlle'))


def reference_sdk():
    config = json.loads((ROOT / 'titles' / 'mirrorsedge' / 'pipeline.json').read_text(encoding='utf-8'))
    sdk = Path(config['sdk'])
    return sdk if sdk.exists() else None


class Database(unittest.TestCase):
    def test_state_is_the_rules(self):
        config = json.loads((ROOT / 'titles' / 'mirrorsedge' / 'pipeline.json').read_text(encoding='utf-8'))
        sdk = Path(config['sdk'])
        if not sdk.exists():
            self.skipTest(f'no reference SDK sources at {sdk}')
        rows = json.loads((ROOT / 'db' / 'instructions.json').read_text(encoding='utf-8'))
        state = {r['id'] for r in rows if r['any360'] == 'translated'}
        native = {r['id'] for r in rows if r['any360'] == 'native'}
        self.assertEqual(state, cpu_tested.translated(sdk) - native)
        unknown = {r['id'] for r in rows if r['any360'] == 'translated_unknown'}
        self.assertEqual(unknown, {i for i, s in cpu_tested.states(sdk).items() if s == 'translated_unknown'} - native)


class State(unittest.TestCase):
    def test_only_an_undocumented_case_is_apart(self):
        self.assertEqual(cpu_tested.state_of(()), 'translated')
        self.assertEqual(cpu_tested.state_of(('document',)), 'translated_unknown')
        for missing in (('bench',), ('test',), ('difference',), ('difference', 'document'), ('bench', 'document')):
            self.assertIsNone(cpu_tested.state_of(missing))


if __name__ == '__main__':
    unittest.main()
