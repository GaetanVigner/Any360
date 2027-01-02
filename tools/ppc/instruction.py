"""A decoded PowerPC word: its C++ statements, from the family that covers it."""
import json
from pathlib import Path

from ppc import branch, compare, floating, integer, memory, status_string, system, vector
from ppc.common import Unsupported

FAMILIES = (status_string, vector, memory, integer, compare, branch, system, floating)

# The opcodes of the Xenon's instructions and of the words no document at hand settles (tools/xenon_isa.py --words).
OPCODES = {}  # {primary opcode: {mask: {opcode}}}
for _opcode, _mask in json.loads((Path(__file__).parent / 'xenon_words.json').read_text(encoding='utf-8')):
    OPCODES.setdefault(_opcode >> 26, {}).setdefault(_mask, set()).add(_opcode)


def illegal(word):
    """Whether the word names no instruction of the Xenon: the processor takes the illegal instruction exception."""
    return all(word & mask not in opcodes for mask, opcodes in OPCODES.get(word >> 26, {}).items())


class Instruction:
    def __init__(self, address, word):
        self.address, self.word = address, word
        self.fields = (word, word >> 26, (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31, word & 0xFFFF, word & 1)
        self.target = None      # a branch's target inside or outside the function
        self.call = False       # bl
        self.indirect = False   # bctrl: a call through the count register
        self.ends = False       # blr, b, or a branch with no fall-through
        self.conditional = False  # a linked branch that may not be taken
        self.fpu = False        # a floating-point instruction that runs with the flush mode off
        self.table = None       # bctr through a jump table: its targets, entry by entry
        self.mmio = False       # a load or store through ANY360_CPU_MM_LOADn / ANY360_CPU_MM_STOREn (mark_mmio)
        self.vmx = False        # a vector floating-point instruction that runs with the flush mode on
        self.mnemonic = None    # a vector instruction's mnemonic and operands, as the disassembler prints them
        self.operands = ()
        self.code = self.decode()

    def decode(self):
        if illegal(self.word):
            self.ends = True
            return ['__builtin_trap();']
        for family in FAMILIES:
            code = family.decode(self)
            if code is not None:
                return code
        word, op = self.word, self.word >> 26
        raise Unsupported(f'opcode 31 xo {(word >> 1) & 0x3FF}' if op == 31 else f'opcode {op}')

    def set_table(self, index, targets):
        self.table = targets
        self.code = [f'switch (ctx.r{index}.u32) {{']
        self.code += [f'case {n}: goto loc_{target:08X};' if target else f'case {n}: __builtin_trap();'
                      for n, target in enumerate(targets)]
        self.code += ['default: __builtin_trap();', '}']
