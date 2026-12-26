#!/usr/bin/env python3
"""How D3DDevice_DrawVerticesUP ends in a title's generated code (any360::xdk::D3dDrawUp, any360/xdk/d3d_state.h):

  kPlain  after its vertices are copied and the cursor moved, the function returns
  kTail   it then tests bit 0x80 of the device's byte at `flags`, and calls `tail` with the device when it is clear;
          `tail` is null when the title's is a lone return

The form is read from the function's own instructions, every one of them matched. Any other code has no form.
A title's build reads it into its d3d_layout.h (tools/d3d_layout_header.py --generated, any360_d3d_layout); nothing is
written by hand. The reference (Crackdown), which has no such header, ends plain.

  python -I tools/d3d_draw_up.py --form <generated> [<address>]
Prints what the title's header gets and the functions its port sets (BeginVertices, the copy), or fails when the function
has no form read. Without an address, the function is found by its instructions.

  python -I tools/d3d_draw_up.py --check-binds <target> <generated> <sources.txt> <source dir> [<stamp>]
Fails when the target's sources (one path a line in <sources.txt>, relative to <source dir>) bind DrawVerticesUp on a
function of <generated> with no form read, when the d3d_layout.h they are built with does not hold that form, or when the
function calls one at its end that does something and is not bound, or when no source sets g_begin_vertices and
g_vertex_copy to the two functions it calls (any360_check_binds, in a title's build). Writes <stamp> otherwise.
Standard library only, Python 3.8.
"""
import collections
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import xaudio_bindings  # noqa: E402

ASM = re.compile(r'^\s*// ([a-z].*?)\s*$', re.M)
A = '0x[0-9a-f]{8}'
# The register moves of the two compilers' orders: r3 the device, r5 the count, r6 the vertices, r7 the stride.
MOVES = ('mr r29,r7|mr r28,r6|mr r6,r29|mr r31,r3|mr r30,r5', 'mr r28,r6|mr r6,r7|mr r31,r3|mr r30,r5|mr r29,r7')
BODY = (r'mflr r12\|bl %(a)s\|stwu r1,-128\(r1\)\|(?:%(moves)s)\|bl (?P<begin>%(a)s)\|cmplwi r3,0\|beq (?P<skip>%(a)s)\|'
        r'mullw r5,r30,r29\|mr r4,r28\|bl (?P<copy>%(a)s)\|%(end)s\|addi r1,r1,128\|b %(a)s')
PLAIN = r'lwz r11,(?P<begin_end>\d+)\(r31\)\|stw r11,(?P<cursor>\d+)\(r31\)'
TAIL = (r'lbz r10,(?P<flags>\d+)\(r31\)\|' + PLAIN + r'\|rlwinm\. r10,r10,0,0,24\|bne (?P<skip2>%(a)s)\|mr r3,r31\|'
        r'bl (?P<tail>%(a)s)' % {'a': A})
MOVED = '|'.join(re.escape(m) for m in MOVES)
SHAPES = [re.compile(BODY % {'a': A, 'moves': MOVED, 'end': end}) for end in (PLAIN, TAIL)]

Form = collections.namedtuple('Form', 'begin copy flags tail empty')
BIND = re.compile(r'\bDrawVerticesUp\b')
ADDRESS = re.compile(r'(?:\b|sub_)([0-9A-Fa-f]{8})\b')
CASE = re.compile(r'case|__imp__|original', re.I)
DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?sub_([0-9A-F]{8})\)', re.M)
NEEDLE = b'// mullw r5,r30,r29'  # an instruction of every form: the files without it are not read further
LAYOUT = 'd3d_layout.h'
GIVEN = re.compile(r'^\s*l\.draw_up = \{any360::xdk::D3dDrawUpEnd::(kPlain|kTail), (\d+)u, (nullptr|&sub_[0-9A-F]{8})\};', re.M)
REFERENCE = ('kPlain', 0, 'nullptr')


def body_of(found, address):
    return [m.group(1) for m in ASM.finditer(found[address])] if address in found else None


def form_of(address, found):
    """The Form of the function at `address` among `found` ({address: its generated text}), or None; ValueError when the
    function its end calls is not among them."""
    body = body_of(found, address)
    if not body:
        return None
    m = next((m for m in (shape.fullmatch('|'.join(body)) for shape in SHAPES) if m), None)
    if not m:
        return None
    # Both branches go to the frame's release, the last instruction but one.
    out = int(address, 16) + 4 * (len(body) - 2)
    got = m.groupdict()
    if any(int(got[k], 16) != out for k in ('skip', 'skip2') if got.get(k)):
        return None
    call = {k: got[k][2:].upper() for k in ('begin', 'copy')}
    if 'tail' not in got:
        return Form(call['begin'], call['copy'], None, None, False)
    tail = got['tail'][2:].upper()
    end = body_of(found, tail)
    if not end:
        raise ValueError('sub_%s calls sub_%s at its end, which is not in the generated code' % (address, tail))
    return Form(call['begin'], call['copy'], int(got['flags']), tail, end == ['blr'])


def read_form(generated, address):
    address = address.upper()
    found = dict(xaudio_bindings.functions_at(generated, {address}).items())
    m = SHAPES[1].fullmatch('|'.join(body_of(found, address) or []))
    if m:
        found.update(xaudio_bindings.functions_at(generated, {m.group('tail')[2:].upper()}).items())
    return form_of(address, found)


def find(generated):
    """{address: Form} of the folder's functions of a form read."""
    out = {}
    for path in sorted(Path(generated).glob('*_recomp.*.cpp')):
        data = path.read_bytes()
        if NEEDLE not in data:
            continue
        text = data.decode('utf-8', errors='replace').replace('\r\n', '\n')
        starts = list(DEFINE.finditer(text))
        for m, after in zip(starts, starts[1:] + [None]):
            body = '|'.join(ASM.findall(text, m.end(), after.start() if after else len(text)))
            if any(shape.fullmatch(body) for shape in SHAPES):
                form = read_form(generated, m.group(1))
                if form:
                    out[m.group(1)] = form
    return out


def title_form(generated):
    """The form the folder's DrawVerticesUP has; None without such a function, or with several that end differently."""
    forms = list(find(generated).values())
    return forms[0] if forms and len({given(f) for f in forms}) == 1 else None


def given(form):
    """The form as a header holds it: (end, flags, tail)."""
    if form.tail is None:
        return REFERENCE
    return ('kTail', form.flags, 'nullptr' if form.empty else '&sub_' + form.tail)


def expression(form):
    return '{any360::xdk::D3dDrawUpEnd::%s, %du, %s}' % given(form)


def lines_for(form):
    return ['d3d_layout.h: l.draw_up = %s;' % expression(form),
            'g_begin_vertices: sub_%s' % form.begin, 'g_vertex_copy: sub_%s' % form.copy]


def header_of(sources):
    """The d3d_layout.h the sources are built with: the build's (any360_d3d_layout adds it to them), else the one beside
    one of them; None without."""
    for path in list(sources) + [p.with_name(LAYOUT) for p in sources]:
        if path.name == LAYOUT and path.is_file():
            return path
    return None


def check_binds(target, generated, sources):
    """(errors, notes, bindings checked)."""
    skip, binds, texts, errors, notes, checked = Path(generated).resolve(), [], [], [], [], 0

    def blank(m):
        return re.sub(r'[^\n]', ' ', m.group(0))
    for path in sources:
        if skip in path.resolve().parents or not path.is_file() or path.name == LAYOUT:
            continue
        text = path.read_text(encoding='utf-8', errors='replace')
        code = xaudio_bindings.DEFINE.sub(blank, xaudio_bindings.COMMENT_OR_STRING.sub(blank, text))
        texts.append(code)
        for m in BIND.finditer(code):
            start = max(code.rfind(c, 0, m.start()) + 1 for c in ';{}')
            named = list(ADDRESS.finditer(code, start, m.start()))
            line = code.count('\n', 0, m.start()) + 1
            if not named:
                errors.append('%s:%d: error: %s: DrawVerticesUp named with no address that can be read' % (path, line, target))
                continue
            head = code[max(start, code.rfind('\n', 0, named[-1].start()) + 1):m.start()]
            if not CASE.search(head):
                binds.append((path, line, named[-1].group(1).upper()))
    if not any(Path(generated).glob('*_recomp.*.cpp')):
        return errors, notes, checked
    header = header_of(sources)
    m = GIVEN.search(header.read_text(encoding='utf-8', errors='replace')) if header else None
    held = (m.group(1), int(m.group(2)), m.group(3)) if m else None if header else REFERENCE
    for path, line, address in binds:
        where = '%s:%d: ' % (path, line)
        if address not in xaudio_bindings.functions_at(generated, {address}):
            notes.append('%s%s: sub_%s is not in %s, not checked' % (where, target, address, generated))
            continue
        checked += 1
        try:
            form = read_form(generated, address)
        except ValueError as e:
            errors.append('%serror: %s: %s' % (where, target, e))
            continue
        if form is None:
            errors.append('%serror: %s: the generated code of sub_%s (%s) is of no DrawVerticesUP form read: leave it '
                          'unbound' % (where, target, address, generated))
            continue
        if held != given(form):
            errors.append('%serror: %s: DrawVerticesUP sub_%s ends as %s, %s. Let the build make the header: '
                          'any360_d3d_layout(%s <title> <generated folder>)' % (
                              where, target, address, expression(form),
                              '%s does not say so' % header if header else 'and the target has no d3d_layout.h', target))
        for name, called in (('g_begin_vertices', form.begin), ('g_vertex_copy', form.copy)):
            if not any(re.search(r'\b%s\s*=[^;,=]*%s\b' % (name, called), code, re.I) for code in texts):
                errors.append('%serror: %s: DrawVerticesUP sub_%s is bound and no source sets d3d_state::%s to sub_%s: the '
                              'native would leave every call to the title\'s code' % (where, target, address, name, called))
        if form.tail and not form.empty and not any(
                re.search(r'\b\w*BIND\w*\s*\(\s*(?:0[xX])?%s\b' % form.tail, code, re.I) for code in texts):
            errors.append('%serror: %s: DrawVerticesUP sub_%s calls sub_%s at its end, which is not a lone blr and is not '
                          'bound: bind it, or leave sub_%s unbound' % (where, target, address, form.tail, address))
    return errors, notes, checked


def write_check(args):
    if len(args) not in (4, 5):
        sys.exit(__doc__)
    target, generated, listed, source_dir = args[:4]
    sources = [Path(source_dir) / s for s in Path(listed).read_text(encoding='utf-8').split('\n') if s]
    errors, notes, checked = check_binds(target, generated, sources)
    for note in notes:
        print(note)
    if errors:
        sys.exit('\n'.join(errors))
    print('%s: %d DrawVerticesUP form%s checked' % (target, checked, '' if checked == 1 else 's'))
    if len(args) == 5:
        Path(args[4]).write_text('', encoding='utf-8')
    return 0


def main():
    args = sys.argv[1:]
    if args[:1] == ['--check-binds']:
        return write_check(args[1:])
    if len(args) not in (2, 3) or args[0] != '--form':
        sys.exit(__doc__)
    try:
        form = read_form(args[1], args[2]) if len(args) == 3 else title_form(args[1])
    except ValueError as e:
        sys.exit(str(e))
    if form is None:
        sys.exit('%s is of no DrawVerticesUP form read' % (
            'sub_' + args[2].upper() if len(args) == 3 else 'not one function of ' + args[1]))
    print('\n'.join(lines_for(form)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
