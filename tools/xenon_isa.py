#!/usr/bin/env python3
"""Which ids of db/instructions.json are instructions of the Xenon, from the manuals and the encoding table, never from
what the reference recompiler handles. One answer for each id:

  instruction  a manual describes it: IBM's Programming Environments Manual of 10 June 2003, chapter 8 (its titles give
               the encoding), Motorola's AltiVec manual, chapter 6 (its figures give the extended opcode), or the list
               of the console's VMX128 opcodes; or a known title's code has it (`used`, no manual);
  form         the same words as an `instruction`, or some of them: an old POWER name, a simplified mnemonic, a hinted
               branch, mfspr / mtspr of one register. `of` names the instruction;
  other        every row of the id names only processors that are not the Xenon (403, 440, Book E, SPE, 601, POWER,
               POWER6...) and no manual has it. `reads` is the instruction the Xenon takes the word for, if any;
               `invalid_form_of` the one whose reserved bits the word has wrong; without either the word is illegal, and
               the translation traps;
  unknown      none of these: no document at hand says whether the console has it.

The manuals' facts (names and encodings) are in tools/ppc/manuals.json, written by --extract from the text of the
reference SDK's docs/ppc (pdftotext -layout of the two PDFs, and vmx128.txt).

  python -I tools/xenon_isa.py --sdk <the reference SDK's sources> [--list <answer>]
  python -I tools/xenon_isa.py --sdk <...> --extract <core text> <altivec text> <vmx128 text>
  python -I tools/xenon_isa.py --sdk <...> --words    (tools/ppc/xenon_words.json, what the translator traps on)
"""
import argparse
import json
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import ppc_encodings  # noqa: E402

WORDS = ROOT / 'tools' / 'ppc' / 'xenon_words.json'
MANUALS = ROOT / 'tools' / 'ppc' / 'manuals.json'
ENCODING = re.compile(r"x.\s?([0-9A-F]{4}) ([0-9A-F]{4}).\s*\)")
HEADING = re.compile(r'^([a-z][a-z0-9]{0,11}\.?)\s{3,}.*?\b\1$')
# Processors of the encoding table that are not the Xenon: POWER, POWER2, 601, 64-bit bridge, 403, Book E, 440, SPE,
# isel, EFS, branch locking, PMR, cache locking, RFMCI, e300, POWER6. A row that also names one of XENON is not theirs.
# (The table's POWER5 and VMX128 are the same bit, so its POWER5 rows answer `unknown`.)
XENON = 0x1 | 0x40 | 0x200 | 0x4000 | 0x10000 | 0x1000000 | 0x8000000

# The bits that name an instruction, by primary opcode: the other bits of a mask are fields that must be zero, and a word
# with one of them set is an invalid form of the instruction, not an illegal one.
NAMING = {0: 0x7FE, 4: 0x7FF, 5: 0x7FF, 6: 0x7FF, 19: 0x7FE, 30: 0x1E, 31: 0x7FE, 58: 3, 59: 0x7FE, 62: 3, 63: 0x7FE}


def extract(core, altivec, vmx128, mnemonics):
    """{'core': {'names': [name], 'encodings': [word]}, 'altivec': {name: [opcode, extended opcode]}, 'vmx128': [name]}
    of the manuals' texts, the names of `mnemonics` only. The names and the encodings of the 2003 manual are two lists:
    its text puts a page's heading before the title with the encoding, and misprints the OE / Rc / LK of some forms
    (addeo, nego, divwo, ba), so a name is matched with the encoding of the table's row (documented())."""
    names = {n for line in core.splitlines() for n in re.findall(r'^\s*([a-z][a-z0-9]{0,9}\.?)(?=\s|$)', line)}
    encodings = {int(a + b, 16) for a, b in ENCODING.findall(core)}
    manuals = {'core': {'names': sorted(names & mnemonics), 'encodings': sorted(encodings)}, 'altivec': {}, 'vmx128': []}
    forms = set()
    for line in altivec.splitlines():
        heading = HEADING.match(line.strip())
        if heading:
            forms = {heading.group(1)}
            continue
        layout = re.match(r'^\s*(04|31)\s+\S.*?\s(\d+)(?:\s+0)?\s*$', line)
        if layout:
            for form in forms - set(manuals['altivec']):
                manuals['altivec'][form] = [int(layout.group(1)), int(layout.group(2))]
            forms = set()
            continue
        # The syntax lines between the heading and the figure: dss's second is dssall. mtvscr's has the extended opcode.
        syntax = re.match(r'^([a-z][a-z0-9]{2,9})(?:\s+[a-zA-Z,]+(?:\s+\(.*\)|\s+(\d{4}))?)?$', line.strip())
        if forms and syntax and syntax.group(1) in mnemonics:
            forms.add(syntax.group(1))
            if syntax.group(2):
                manuals['altivec'][syntax.group(1)] = [4, int(syntax.group(2))]
    manuals['vmx128'] = sorted(set(re.findall(r'^\s*((?:lv|stv|v)[a-z0-9]*128)\s', vmx128, re.M)))
    return manuals


def documented(rows, manuals):
    """{id: the manual} of the ids whose name and encoding a manual has."""
    found = {}
    names, encodings = set(manuals['core']['names']), set(manuals['core']['encodings'])
    altivec, vmx128 = manuals['altivec'], set(manuals['vmx128'])
    for row in rows:
        name = row.mnemonic.rstrip('+-')
        # OE, Rc or LK, AA: the title's encoding has them clear.
        if name in names and any(row.opcode & ~bits in encodings for bits in (0, 1, 2, 3, 0x400, 0x401)):
            found.setdefault(row.id, 'core')
        plain = name.rstrip('.')
        for entry in (plain, plain + 'x'):
            if entry in altivec and row.flags & 0x200:
                op, extended = altivec[entry]
                width = 0x3F if op == 4 and 32 <= extended < 48 else 0x3FF if '.' in name or entry != plain else 0x7FF
                bits = row.opcode >> 1 & 0x3FF if op == 31 else row.opcode & width
                if row.opcode >> 26 == op and bits == extended & (0x3FF if op == 31 else width):
                    found.setdefault(row.id, 'altivec')
        if plain in vmx128 and row.flags & 0x1000000:
            found.setdefault(row.id, 'vmx128')
    return found


def classify(rows, manuals, used=()):
    """{id: {'answer': ..., 'by' / 'of' / 'reads': ...}} for every id of the table."""
    sources = documented(rows, manuals)
    by_id = {}
    for row in rows:
        by_id.setdefault(row.id, []).append(row)
    basis = [r for r in rows if r.id in sources or r.id in used]

    def wider(row, strict):
        """The instruction whose words include all of the row's, the narrowest one."""
        match = [b for b in basis if b.id != row.id and row.opcode & b.mask == b.opcode and b.mask & ~row.mask == 0
                 and not (strict and b.mask == row.mask and b.id in used and b.id not in sources)]
        return max(match, key=lambda b: bin(b.mask).count('1')) if match else None

    answers = {}
    for ident, forms in by_id.items():
        foreign = all(not row.flags & XENON for row in forms)
        whole = wider(forms[0], False)
        # An operation of POWER or the 601 whose word PowerPC kept is that instruction under its old name; a word of an
        # embedded processor's that means something else here is not.
        kept = foreign and all(row.flags & 0x22 for row in forms)
        if ident in sources:
            answers[ident] = {'answer': 'instruction', 'by': sources[ident]}
        elif whole and (not foreign or kept):
            answers[ident] = {'answer': 'form', 'of': whole.id}
        elif ident in used:
            answers[ident] = {'answer': 'instruction', 'by': 'used'}
        elif foreign:
            overlap = whole or next((b for b in basis if forms[0].opcode & b.mask == b.opcode), None)
            answers[ident] = {'answer': 'other', 'reads': overlap.id} if overlap else {'answer': 'other'}
            if not overlap:
                word = forms[0].opcode
                near = next((b for b in basis if (word ^ b.opcode) & b.mask & naming(b) == 0), None)
                if near:
                    answers[ident]['invalid_form_of'] = near.id
        else:
            answers[ident] = {'answer': 'unknown'}
    # Another processor's word that is also an unknown id's: what the console does with it is as unknown.
    open_rows = [row for row in rows if answers[row.id]['answer'] == 'unknown']
    for ident, forms in by_id.items():
        if answers[ident] == {'answer': 'other'} and any(
                (forms[0].opcode ^ row.opcode) & row.mask & naming(row) == 0 for row in open_rows):
            answers[ident] = {'answer': 'unknown'}
    return answers


def naming(row):
    return 0xFC000000 | NAMING.get(row.opcode >> 26, 0)


def words(rows, answers):
    """[[opcode, mask]] of every instruction, and of what may be one: a word that matches none is illegal."""
    table = set()
    for row in rows:
        if answers[row.id]['answer'] in ('instruction', 'unknown'):
            mask = row.mask & naming(row)
            table.add((row.opcode & mask, mask))
    return sorted(table)


def root(answers, ident):
    """The instruction a form stands for, through the forms between; the id itself for the others."""
    while answers[ident]['answer'] == 'form':
        ident = answers[ident]['of']
    return ident


def samples(row, count=8):
    """Words of a row: its operand fields filled in turn with bits of a fixed sequence, the ones its operands refuse, the
    invalid update forms (rA 0, rA = rD) and the bcctr that decrement CTR left out."""
    out, state = [], 0x2545F491
    for _ in range(400):
        state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
        word = row.opcode | (state ^ state >> 7) & ~row.mask & 0x03FFFFFF  # some masks leave out a primary opcode bit
        d, a, b = word >> 21 & 31, word >> 16 & 31, word >> 11 & 31
        if word >> 26 == 19 and word >> 1 & 0x3FF == 528 and not d & 4:  # bcctr that decrements: invalid
            continue
        if a in (0, d, b) and not row.mask >> 16 & 31 or any(
                ppc_encodings.INVALID[o](word) for o in row.operands if o in ppc_encodings.INVALID and o != 'NSI'):
            continue
        if word not in out:
            out.append(word)
        if len(out) == count:
            break
    return out


def load(sdk, used=None):
    if used is None:
        used = {r['id'] for r in json.loads((ROOT / 'db' / 'instructions.json').read_text(encoding='utf-8')) if r['titles']}
    return classify(ppc_encodings.load(sdk), json.loads(MANUALS.read_text(encoding='utf-8')), used)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--list')
    parser.add_argument('--words', action='store_true')
    parser.add_argument('--extract', type=Path, nargs=3)
    args = parser.parse_args()
    rows = ppc_encodings.load(args.sdk)
    if args.extract:
        manuals = extract(*(p.read_text(encoding='utf-8', errors='replace') for p in args.extract),
                          {row.mnemonic.rstrip('+-') for row in rows})
        MANUALS.write_bytes((json.dumps(manuals, indent=0, sort_keys=True) + '\n').encode())
        print('xenon_isa: ' + ', '.join(f'{k} {len(v)}' for k, v in manuals.items()))
        return
    answers = load(args.sdk)
    if args.words:
        table = words(rows, answers)
        WORDS.write_bytes((json.dumps(table, separators=(',', ':')).replace('],', '],\n') + '\n').encode())
        print(f'xenon_isa: {len(table)} opcodes to {WORDS.name}')
        return
    names = {r.id: r.mnemonic for r in reversed(rows)}
    print(f'xenon_isa: {len(answers)} ids:', dict(Counter(a['answer'] for a in answers.values())),
          dict(Counter(a['by'] for a in answers.values() if 'by' in a)))
    for ident, a in answers.items():
        if a['answer'] == args.list:
            other = a.get('of') or a.get('reads')
            print(' ', names[ident], a.get('by', ''), names[other] if other else '')


if __name__ == '__main__':
    main()
