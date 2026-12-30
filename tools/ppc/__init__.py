"""The PowerPC translator's parts (tools/ppc_translate.py is the command and what the other tools import).

common: the word's helpers and the statements every family writes. One module a family of db/instructions.json, each
with decode(instr), the C++ statements of a word it covers, None for any other word: integer, compare, branch, memory
(load / store / cache), floating, vector (VMX / VMX128), system. instruction: a decoded word, from the family that
covers it. flow: the control flow around the instructions (a function's extent, jump tables, helpers, imports, calls).
"""
