"""Tests for tools/cpu_e2e.py's block markers and constants: python -I tools/test_cpu_e2e.py."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import cpu_e2e  # noqa: E402

HEADER = '''#pragma once
inline void sub_82000000(Ctx& ctx, const Memory& base);

inline void sub_82000000(Ctx& ctx, const Memory& base) {
  uint32_t ea;
  ctx.cr6.compare<uint32_t>(ctx.r3.u32, 61, ctx.xer);
  if (ctx.cr6.eq) goto loc_82000010;
  ctx.lr = 0x82000008;
  sub_82000100(ctx, base);
  ctx.r3.u64 = ctx.r3.u64 & 0xFFFF00ull;
  goto loc_82000014;
  ctx.r4.s64 = 1;
loc_82000010:
  ctx.cr0.compare<int32_t>(ctx.r4.s32, -2, ctx.xer);
  if (ctx.cr0.lt) return;
loc_82000014:
  ANY360_CPU_CALL_IMPORT(ctx, base, xboxkrnl, 304);
  { sub_82000200(ctx, base); return; }
}
'''


class WithBlocks(unittest.TestCase):
    def setUp(self):
        self.text, self.blocks = cpu_e2e.with_blocks(cpu_e2e.with_steps(HEADER))
        self.lines = self.text.split('\n')

    def test_blocks_and_their_lines(self):
        starts = [self.lines[first - 1].strip() for _, first, _, _ in self.blocks]
        self.assertEqual(starts, [f'ANY360_CPU_BLOCK({i});' for i in range(len(self.blocks))])
        firsts = [self.lines[first].strip() for _, first, _, _ in self.blocks]
        self.assertEqual(firsts, ['uint32_t ea;', 'ctx.lr = 0x82000008;', 'ctx.r3.u64 = ctx.r3.u64 & 0xFFFF00ull;',
                                  'ctx.r4.s64 = 1;', 'ctx.cr0.compare<int32_t>(ctx.r4.s32, -2, ctx.xer);',
                                  'ANY360_CPU_CALL_IMPORT(ctx, base, xboxkrnl, 304);',
                                  '{ sub_82000200(ctx, base); return; }'])
        self.assertEqual([dead for *_, dead in self.blocks], [False, False, False, True, False, False, False])
        self.assertTrue(all(f == 'sub_82000000' for f, *_ in self.blocks))

    def test_each_block_ends_before_the_next_starts(self):
        for (_, _, last, _), (_, first, _, _) in zip(self.blocks, self.blocks[1:]):
            self.assertLess(last, first)
        self.assertEqual(self.lines[self.blocks[-1][2] - 1].strip(), '{ sub_82000200(ctx, base); return; }')

    def test_lines_in_the_header_without_marks(self):
        plain = cpu_e2e.with_steps(HEADER).split('\n')
        for (_, first, last, _), (_, plain_first, plain_last, _) in zip(self.blocks, cpu_e2e.compared_lines(self.blocks)):
            self.assertEqual(plain[plain_first - 1], self.lines[first])
            self.assertEqual(plain[plain_last - 1], self.lines[last - 1])

    def test_the_macro_is_defined_and_declarations_left_alone(self):
        self.assertIn('#define ANY360_CPU_BLOCK(n)', self.lines)
        self.assertEqual(self.text.count('ANY360_CPU_BLOCK('), len(self.blocks) + 1)


class JumpTable(unittest.TestCase):
    def test_a_switch_leaves_its_block_and_what_follows_unlabelled_is_dead(self):
        text, blocks = cpu_e2e.with_blocks(cpu_e2e.with_steps('''#pragma once
inline void sub_82000000(Ctx& ctx, const Memory& base) {
  ctx.r11.u64 = ctx.r3.u64;
  switch (ctx.r11.u32) {
  case 0: goto loc_82000010;
  case 1: goto loc_82000014;
  default: __builtin_trap();
  }
  ctx.r3.s64 = 7;
loc_82000010:
  ctx.r3.s64 = 1;
loc_82000014:
  return;
}
'''))
        lines = text.split('\n')
        self.assertEqual([lines[first].strip() for _, first, _, _ in blocks],
                         ['ctx.r11.u64 = ctx.r3.u64;', 'ctx.r3.s64 = 7;', 'ctx.r3.s64 = 1;', 'return;'])
        self.assertEqual([dead for *_, dead in blocks], [False, True, False, False])
        self.assertNotIn('ANY360_CPU_BLOCK', '\n'.join(l for l in lines if l.startswith('  case ')))
        self.assertIn('  default: ANY360_CPU_UNREACHABLE();', lines)
        self.assertNotIn('__builtin_trap();', '\n'.join(l for l in lines if not l.startswith('#define')))


class Shards(unittest.TestCase):
    TWO = HEADER + '''
inline void sub_82000100(Ctx& ctx, const Memory& base) {
  ctx.r3.u64 = 0;
}
'''

    def test_each_definition_in_its_shard_and_declarations_external(self):
        text = cpu_e2e.sharded(self.TWO, {'sub_82000000': 1, 'sub_82000100': 0}, 2)
        lines = text.split('\n')
        self.assertIn('ANY360_CPU_E2E_LINKAGE void sub_82000000(Ctx& ctx, const Memory& base);', lines)
        self.assertNotIn('inline void', text)
        first = lines.index('ANY360_CPU_E2E_LINKAGE void sub_82000000(Ctx& ctx, const Memory& base) {')
        self.assertEqual(lines[first - 1], '#if ANY360_CPU_E2E_SHARD(1)')
        second = lines.index('ANY360_CPU_E2E_LINKAGE void sub_82000100(Ctx& ctx, const Memory& base) {')
        self.assertEqual(lines[second - 1], '#if ANY360_CPU_E2E_SHARD(0)')
        self.assertEqual(lines[second + 2:second + 4], ['}', '#endif'])
        self.assertEqual(text.count('#if ANY360_CPU_E2E_SHARD('), 2)
        self.assertEqual(lines.count('#endif') - cpu_e2e.SHARD_MACRO.count('#endif'), 2)

    def test_blocks_keep_their_lines(self):
        stepped = cpu_e2e.sharded(cpu_e2e.with_steps(self.TWO), {}, 3)
        marked, blocks = cpu_e2e.with_blocks(stepped)
        self.assertEqual(len(blocks), len(cpu_e2e.with_blocks(cpu_e2e.with_steps(self.TWO))[1]))
        plain, marked_lines = stepped.split('\n'), marked.split('\n')
        for (_, first, last, _), (_, plain_first, plain_last, _) in zip(blocks, cpu_e2e.compared_lines(blocks)):
            self.assertEqual(plain[plain_first - 1], marked_lines[first])
            self.assertEqual(plain[plain_last - 1], marked_lines[last - 1])
        self.assertEqual(stepped.count(cpu_e2e.STEP), cpu_e2e.with_steps(self.TWO).count(cpu_e2e.STEP))

    def test_shards_cut_at_about_equal_sizes(self):
        order = [(0x82000000 + 4 * i, ['x'] * 10) for i in range(8)]
        found = cpu_e2e.shards(order, 4)
        self.assertEqual(sorted(found.values()), [0, 0, 1, 1, 2, 2, 3, 3])
        self.assertEqual(set(cpu_e2e.shards(order, 1).values()), {0})


def leaf_constants(text, **limit):
    return cpu_e2e.tree_facts([(0x82000000, text.splitlines())], **limit)[0x82000000][0]


class Constants(unittest.TestCase):
    def test_a_tree_counts_each_function_once(self):
        compare = '  ctx.cr0.compare<int32_t>(ctx.r3.s32, {}, ctx.xer);'
        order = [(0x82000010, [compare.format(9), '  ANY360_CPU_GLOBAL_LOCK_STATE();']),
                 (0x82000000, [compare.format(5), compare.format(5), '  sub_82000010(ctx, base);', '  sub_82000010(ctx, base);',
                               '  sub_82000000(ctx, base);', '  sub_82FFFFF0(ctx, base);', compare.format(9)]),
                 (0x82000020, [compare.format(7)])]
        facts = cpu_e2e.tree_facts(order)
        self.assertEqual(facts, {0x82000010: ([9], True), 0x82000000: ([5, 9], True), 0x82000020: ([7], False)})

    def test_compares_masks_and_bounds(self):
        found = leaf_constants(HEADER + '  if (ctx.r4.s32 == -1 || ctx.r4.u32 < 7u) ANY360_CPU_TRAP(ctx, base, 0);\n'
                                  '  ctx.r5.u64 = ctx.r6.u64 & 48;\n'
                                  '  ctx.cr7.compare<uint32_t>(ctx.r3.u32, 61, ctx.xer);\n')
        self.assertEqual(found, [61, 7, 48, 0xFFFF00, 0xFFFFFFFE])

    def test_limit(self):
        text = ''.join(f'ctx.cr0.compare<int32_t>(ctx.r3.s32, {k}, ctx.xer);\n' for k in range(2, 100))
        self.assertEqual(len(leaf_constants(text, limit=10)), 10)


class SupportedByModel(unittest.TestCase):
    PATTERN = cpu_e2e.re.compile('BAD')

    def check(self, bodies, address):
        facts = lambda a: cpu_e2e.support_facts(bodies, a, [self.PATTERN])
        return cpu_e2e.supported_by_model(facts, address, self.PATTERN)

    def test_a_call_cycle_answers_the_same_from_either_end(self):
        bodies = {'82000000': 'sub_82000100(ctx, base);\nsub_82000200(ctx, base);',
                  '82000100': 'sub_82000000(ctx, base);', '82000200': 'BAD'}
        self.assertFalse(self.check(bodies, '82000000'))
        self.assertFalse(self.check(bodies, '82000100'))
        bodies['82000200'] = 'ok'
        self.assertTrue(self.check(bodies, '82000100'))

    def test_a_missing_callee_and_a_match_in_a_comment(self):
        self.assertFalse(self.check({'82000000': 'sub_82000100(ctx, base);'}, '82000000'))
        self.assertTrue(self.check({'82000000': '  // BAD\nok'}, '82000000'))


class TreeTranslates(unittest.TestCase):
    def test_a_cycle_with_a_callee_that_does_not_translate(self):
        facts = {0x10: (frozenset(), (0x20,)), 0x20: (frozenset(), (0x10, 0x30)), 0x30: None}
        self.assertFalse(cpu_e2e.tree_translates(facts.get, 0x10))
        self.assertFalse(cpu_e2e.tree_translates(facts.get, 0x20))
        facts[0x30] = (frozenset(), ())
        self.assertTrue(cpu_e2e.tree_translates(facts.get, 0x10))


if __name__ == '__main__':
    unittest.main()
