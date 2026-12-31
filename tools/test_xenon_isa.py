#!/usr/bin/env python3
"""tools/xenon_isa.py: the manuals' extraction on a made-up page, and every id of the reference SDK's table: a form's
words are its instruction's, a word of another processor's id is illegal or reads as the instruction named, and the
translator traps on exactly the illegal ones.

  python -I tools/test_xenon_isa.py
"""
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import ppc_encodings  # noqa: E402
import xenon_isa  # noqa: E402
from ppc.instruction import Instruction, illegal  # noqa: E402

TRAP = ['__builtin_trap();']


class Extraction(unittest.TestCase):
    def test_core(self):
        text = "addx      addx\nAdd (x'7C00 0214')\nadd      rD,rA,rB    (OE = 0 Rc = 0)\naddo.    rD,rA,rB    (OE = 1 Rc = 1)\n"
        core = xenon_isa.extract(text, '', '', {'add', 'addo.', 'subf'})['core']
        self.assertEqual(core, {'names': ['add', 'addo.'], 'encodings': [0x7C000214]})

    def test_altivec(self):
        text = ('dss       STRM   (A=0)     dss\n\ndss\ndssall\n\n   31  A 0_0 STRM  0_0000  0000_0    822  0\n'
                'mtvscr        mtvscr\nmtvscr       vB      1604\n 04  00_000  0_0000  vB\n')
        self.assertEqual(xenon_isa.extract('', text, '', {'dss', 'dssall', 'mtvscr'})['altivec'],
                         {'dss': [31, 822], 'dssall': [31, 822], 'mtvscr': [4, 1604]})


class Table(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        config = json.loads((ROOT / 'titles' / 'mirrorsedge' / 'pipeline.json').read_text(encoding='utf-8'))
        sdk = Path(config['sdk'])
        if not sdk.exists():
            raise unittest.SkipTest(f'no reference SDK sources at {sdk}')
        cls.rows, cls.answers = ppc_encodings.load(sdk), xenon_isa.load(sdk)
        cls.by_id = {}
        for row in cls.rows:
            cls.by_id.setdefault(row.id, []).append(row)

    def test_opcodes_are_the_answers(self):
        self.assertEqual([list(w) for w in xenon_isa.words(self.rows, self.answers)],
                         json.loads(xenon_isa.WORDS.read_text(encoding='utf-8')))

    def test_forms_are_their_instructions_words(self):
        for ident, answer in self.answers.items():
            if answer['answer'] == 'form':
                root = xenon_isa.root(self.answers, ident)
                self.assertEqual(self.answers[root]['answer'], 'instruction', ident)
                for word in xenon_isa.samples(self.by_id[ident][0]):
                    self.assertTrue(any(word & r.mask == r.opcode for r in self.by_id[root]), f'{ident} {word:08X}')

    def test_no_instruction_is_illegal(self):
        for ident, answer in self.answers.items():
            if answer['answer'] != 'other':
                for word in xenon_isa.samples(self.by_id[ident][0]):
                    self.assertFalse(illegal(word), f'{ident} {word:08X}')

    def test_other_processors(self):
        trapped = 0
        for ident, answer in self.answers.items():
            if answer['answer'] == 'other':
                words = xenon_isa.samples(self.by_id[ident][0])
                if len(answer) == 1:
                    self.assertTrue(illegal(self.by_id[ident][0].opcode) or any(map(illegal, words)), ident)
                for word in words:
                    if illegal(word):
                        trapped += 1
                        instruction = Instruction(0x82000000, word)
                        self.assertEqual((instruction.code, instruction.ends), (TRAP, True), f'{ident} {word:08X}')
        self.assertGreater(trapped, 1000)

    def test_zero_is_illegal(self):
        self.assertTrue(illegal(0))


if __name__ == '__main__':
    unittest.main()
