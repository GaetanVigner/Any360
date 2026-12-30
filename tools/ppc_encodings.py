"""The encodings of the PowerPC and VMX128 instruction ids of db/instructions.json, read from the reference SDK's
disassembler table (thirdparty/disasm/ppc-dis.c): for each row the mnemonic, the opcode bits, the mask, the processors
its flags name, its operands and its id. The table's C macros are evaluated here.

`find(rows, word)` names a word as the recompiler does: the first row of the table whose bits match, for its processor
(the Cell dialect: 64-bit PowerPC, POWER4, AltiVec, VMX128, and the 403 / 601 / classic additions the table turns on by
default), whose operands the table accepts."""
import re

DEFINE = re.compile(r'^[ \t]*#define[ \t]+(\w+)(\([\w, ]*\))?[ \t]+((?:.*\\\n)*.*)$', re.M)
ROW = re.compile(r'^\{\s*"([^"]+)",\s*(.*?),\s*\{([^}]*)\},\s*(PPC_INST_\w+)\s*\}', re.M)
COMMENT = re.compile(r'/\*.*?\*/', re.S)
CAST = re.compile(r'\(\s*(?:unsigned\s+)?(?:long|int)\s*\)')


class Row:
    __slots__ = ('mnemonic', 'opcode', 'mask', 'flags', 'operands', 'id')

    def __init__(self, *values):
        for name, value in zip(self.__slots__, values):
            setattr(self, name, value)


def macros(text):
    """The macros of the table as Python callables and values, evaluated on use."""
    scope = {}
    for name, parameters, body in DEFINE.findall(text):
        body = CAST.sub('', COMMENT.sub('', body.replace('\\\n', ' '))).strip()
        body = re.sub(r'\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b', r'\1', body)
        if body:
            scope[name] = (parameters, body)
    return scope


class Scope(dict):
    def __init__(self, definitions):
        super().__init__()
        self.definitions = definitions

    def __missing__(self, name):
        if name not in self.definitions:
            raise KeyError(name)
        parameters, body = self.definitions[name]
        self[name] = value = (self.function(parameters[1:-1], body) if parameters
                              else eval(body, {'__builtins__': {}}, self))
        return value

    def function(self, parameters, body):
        names = [p.strip() for p in parameters.split(',') if p.strip()]
        code = compile(f'({body})', '<macro>', 'eval')

        def call(*values):
            local = Scope(self.definitions)
            local.update(self)
            local.update(zip(names, values))
            return eval(code, {'__builtins__': {}}, local)
        return call


def split(text):
    """The top-level comma-separated parts of a C initializer's text."""
    parts, depth, start = [], 0, 0
    for k, c in enumerate(text):
        depth += (c == '(') - (c == ')')
        if c == ',' and not depth:
            parts.append(text[start:k].strip())
            start = k + 1
    return parts + [text[start:].strip()]


def load(sdk):
    """The table's rows, in its order."""
    text = (sdk / 'thirdparty' / 'disasm' / 'ppc-dis.c').read_text(encoding='utf-8', errors='replace')
    scope = Scope(macros(text))
    begin = text.index('powerpc_opcodes[] = {')
    rows = []
    for mnemonic, fields, operands, ident in ROW.findall(COMMENT.sub('', text[begin:])):
        opcode, mask, flags = (eval(CAST.sub('', p), {'__builtins__': {}}, scope) for p in split(fields))
        rows.append(Row(mnemonic, opcode & 0xFFFFFFFF, mask & 0xFFFFFFFF, flags,
                        tuple(o.strip() for o in operands.split(',') if o.strip() != '0'), ident))
    return rows


def dialect(sdk):
    """The processor bits the recompiler gives the disassembler (kXenonDialect of src/codegen/ppc/disasm.cpp)."""
    text = COMMENT.sub('', (sdk / 'src' / 'codegen' / 'ppc' / 'disasm.cpp').read_text(encoding='utf-8'))
    value = re.search(r'kXenonDialect\s*=(.*?);', re.sub(r'//.*', '', text), re.S).group(1)
    return eval(' '.join(value.split()), {'__builtins__': {}})


def _hinted(bits):
    """The branch hint forms on a POWER4 processor: BO 0b0_1at with at = bits, or 0b1a00t / 0b1a01t."""
    return lambda w: w & 0x17 << 21 != (0x04 | bits) << 21 and w & 0x1D << 21 != (0x18 | (bits & 1)) << 21


def _bo(w):
    bo = (w >> 21) & 31
    return bo & 1 != 0 if bo & 0x14 == 0 else bo != 0x14 if bo & 0x14 == 0x14 else False


def _fxm(w):
    fields = (w >> 12) & 0xFF
    if w >> 20 & 1:
        return fields == 0 or fields & -fields != fields
    return w >> 1 & 0x3FF == 19 and fields != 0


def _sprg(w):
    n = (w >> 16) & 31
    return n <= 3 or (n < 0x10 and w & 0x100 != 0) or not 0x10 <= n <= 0x13


# The operands whose fields the disassembler checks: whether a word is invalid as that row.
INVALID = {
    'BAT': lambda w: (w >> 21) & 31 != (w >> 16) & 31, 'BBA': lambda w: (w >> 16) & 31 != (w >> 11) & 31,
    'RBS': lambda w: (w >> 21) & 31 != (w >> 11) & 31, 'BDM': _hinted(2), 'BDMA': _hinted(2), 'BDP': _hinted(3),
    'BDPA': _hinted(3), 'BO': _bo, 'BOE': _bo, 'FXM': _fxm, 'FXM4': _fxm, 'SPRG': _sprg,
    'NSI': lambda w: True}


def find(rows, word, processor):
    """The table's row that names word for a processor (its flag bits), None when none does."""
    for row in rows:
        if word & row.mask == row.opcode and row.flags & processor and not any(
                INVALID[o](word) for o in row.operands if o in INVALID):
            return row
    return None
