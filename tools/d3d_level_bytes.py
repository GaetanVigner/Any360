#!/usr/bin/env python3
"""D3D_TextureLevelBytes in a title's generated code, and which of its two forms a title's binding must name
(any360::xdk::D3dLevelRows):

  kByKind    the level's height aligned to one block for a line texture (dimension 0), to 32 for the others
  kAlways32  the older runtimes': to 32 blocks for every dimension

The form is the one of the function's own instructions, never of the title's name: their digest (registers, branches
and constants as they are: tools/d3d_textures.py normalize) is one of SHAPES, each proven against the native of its form
on the title's own code by xdk_d3d_level_builds_tests. Any other code has no form: it is not bound.

  python -I tools/d3d_level_bytes.py --check-binds <target> <generated> <sources.txt> <source dir> [<stamp>]
Fails when a binding of the target's sources (one path a line in <sources.txt>, relative to <source dir>) names
TextureLevelBytes (kByKind) or TextureLevelBytes32 (kAlways32) for a function of <generated> of the other form or of
none, or on no address that can be read; a self-test case of the wrong form is only reported. Writes <stamp> otherwise
(layer/host/rexglue/cmake/xaudio_vmaddfp_check.cmake, in every title's build).

  python -I tools/d3d_level_bytes.py --models <out folder> [<title> ...]
Writes the reference models of each title's own function and of the format block function it calls (its recompiled
code, through tools/ppc_model.py), one header a generated folder on this machine (every module of titles/), and
d3d_level_models.h listing them with the form read. Nothing of a title is kept in the repository.

  python -I tools/d3d_level_bytes.py --list [<title> ...]
Prints every function found, its digest and form.
Standard library only, Python 3.8.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_texture_models  # noqa: E402
import d3d_textures  # noqa: E402
import xaudio_bindings  # noqa: E402

NATIVE = {'kByKind': 'TextureLevelBytes', 'kAlways32': 'TextureLevelBytes32'}
SHAPES = d3d_textures.LEVEL_ROWS
MENTION = re.compile(r'\bTextureLevelBytes(32)?\b')
ADDRESS = re.compile(r'(?:\b|sub_)([0-9A-Fa-f]{8})\b')
# A self-test case, not a binding: ANY360_D3D_CASE, a stand-in for the title's own function.
CASE = re.compile(r'case|__imp__|original', re.I)


def rows_of(address, body, saves):
    """The form of the function `body` at `address`, or None: its code is not one that was read."""
    return SHAPES.get(d3d_textures.digest(address, body, saves))


def is_level(body):
    """A function that looks like D3D_TextureLevelBytes: 256 over a block's bytes, the depth's 4 for a volume."""
    return len(body) < 100 and 'li r8,256' in body and any(i.startswith('twllei') for i in body) and \
        any(i.startswith('cmplwi') and i.endswith(',2') for i in body)


def found_in(generated):
    """[(address, body, digest, form or None)] of the folder."""
    funcs, saves = d3d_textures.functions(generated), d3d_textures.helpers(generated)
    return [(a, funcs[a], d3d_textures.digest(a, funcs[a], saves), rows_of(a, funcs[a], saves))
            for a in sorted(funcs) if is_level(funcs[a])]


def block_of(address, body, saves):
    """The format block function it calls: its one call that is not a register save."""
    calls = [int(m.group(1), 16) for m in map(d3d_textures.CALL.match, body) if m]
    calls = [c for c in calls if c not in saves]
    if len(calls) != 1:
        raise ValueError('sub_%08X calls %d functions, not 1' % (address, len(calls)))
    return calls[0]


def uses(source):
    """([(line, address, native, bound)], [lines of mentions with no address]) of a C++ source."""
    def blank(m):
        return re.sub(r'[^\n]', ' ', m.group(0))
    code = xaudio_bindings.DEFINE.sub(blank, xaudio_bindings.COMMENT_OR_STRING.sub(blank, source))
    out, unread, last = [], [], 0
    for m in MENTION.finditer(code):
        # Its address: the last one before it, in the same statement and after the native named before.
        start = max([last] + [code.rfind(c, 0, m.start()) + 1 for c in ';{}'])
        named, last = list(ADDRESS.finditer(code, start, m.start())), m.end()
        line = code.count('\n', 0, m.start()) + 1
        if not named:
            unread.append(line)
            continue
        head = code[max(start, code.rfind('\n', 0, named[-1].start()) + 1):m.start()]
        out.append((line, named[-1].group(1).upper(), m.group(0), not CASE.search(head)))
    return out, unread


def check_binds(target, generated, sources):
    """(errors, notes, bindings checked) of the sources' forms against the generated folder's code."""
    skip, named, errors, notes, checked = Path(generated).resolve(), [], [], [], 0
    for path in sources:
        if skip in path.resolve().parents or not path.is_file():
            continue
        found, unread = uses(path.read_text(encoding='utf-8', errors='replace'))
        named += [(path,) + u for u in found]
        errors += ['%s:%d: error: %s: TextureLevelBytes named with no address that can be read' % (path, line, target)
                   for line in unread]
    if not named or not any(Path(generated).glob('*_recomp.*.cpp')):
        return errors, notes, checked
    bodies = xaudio_bindings.functions_at(generated, {u[2] for u in named})
    saves = d3d_textures.helpers(generated)
    for path, line, address, native, bound in named:
        where = '%s:%d: ' % (path, line)
        if address not in bodies:
            notes.append('%s%s: sub_%s is not in %s, not checked' % (where, target, address, generated))
            continue
        checked += bound
        body = [m.group(1) for m in map(d3d_textures.ASM.match, bodies[address].splitlines()) if m]
        rows = rows_of(int(address, 16), body, saves)
        if rows and NATIVE[rows] == native:
            continue
        text = ('its generated code (%s) is of no form read: leave it unbound' % generated if not rows else
                'its generated code (%s) aligns the rows %s: use %s' % (generated, rows, NATIVE[rows]))
        if bound:
            errors.append('%serror: %s: sub_%s is bound %s, %s' % (where, target, address, native, text))
        else:
            notes.append('%s%s: the self-test case of sub_%s takes %s, %s' % (where, target, address, native, text))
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
    print('%s: %d D3D_TextureLevelBytes form%s checked' % (target, checked, '' if checked == 1 else 's'))
    if len(args) == 5:
        Path(args[4]).write_text('', encoding='utf-8')
    return 0


def titles_of(names):
    return names or sorted(p.name for p in (ROOT / 'titles').iterdir() if p.is_dir())


def write_models(args):
    out = Path(args[0])
    out.mkdir(parents=True, exist_ok=True)
    rows, includes = [], []
    for title in titles_of(args[1:]):
        for generated in d3d_texture_models.folders(title):
            saves = d3d_textures.helpers(str(generated))
            for address, body, shape, form in found_in(str(generated)):
                if not form:
                    sys.exit('d3d_level_bytes: %s %s: sub_%08X, a form not read (%s)' % (title, generated.name, address,
                                                                                    shape))
                name = '%s_%s_%08X' % (title, generated.name, address)
                block = block_of(address, body, saves)
                subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py'), str(generated),
                                'd3d_level_' + name, str(out / ('d3d_level_model_%s.h' % name)), '%08X' % address],
                               check=True)
                includes.append('#include "d3d_level_model_%s.h"' % name)
                ns = 'any360::xdk::reference::d3d_level_%s' % name
                rows.append('    {"%s", "%s", 0x%08Xu, 0x%08Xu, &%s::sub_%08X, &%s::sub_%08X, '
                            'any360::xdk::D3dLevelRows::%s},' % (title, generated.name, address, block, ns, address, ns,
                                                                 block, form))
    text = '\n'.join([
        '// Generated by tools/d3d_level_bytes.py: the titles\' D3D_TextureLevelBytes and format block functions as their',
        '// recompiled code runs them (any360/xdk/ppc_model.h). Do not edit.', '#pragma once', '',
        '#include "any360/xdk/d3d.h"'] + includes + [
        '', 'struct D3dLevelModel {',
        '  const char* title;',
        '  const char* module;',
        '  uint32_t level_address, block_address;',
        '  void (*level)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);',
        '  void (*block)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);',
        '  any360::xdk::D3dLevelRows rows;  // read from the function\'s code',
        '};', 'inline const D3dLevelModel kD3dLevelModels[] = {'] + rows + [
        '    {nullptr, nullptr, 0, 0, nullptr, nullptr, any360::xdk::D3dLevelRows::kByKind},', '};']) + '\n'
    target = out / 'd3d_level_models.h'
    if not target.exists() or target.read_text(encoding='utf-8') != text:
        target.write_text(text, encoding='utf-8')
    print('d3d_level_bytes: %d functions' % len(rows))
    return 0


def write_list(names):
    for title in titles_of(names):
        for generated in d3d_texture_models.folders(title):
            funcs, saves = d3d_textures.functions(str(generated)), d3d_textures.helpers(str(generated))
            for address, body, shape, form in found_in(str(generated)):
                block = block_of(address, body, saves)
                print('%s %s sub_%08X %s %s, format block sub_%08X %s' % (
                    title, generated.name, address, shape, form, block,
                    d3d_textures.digest(block, funcs[block], saves) if block in funcs else 'not kept'))
    return 0


def main():
    args = sys.argv[1:]
    if args[:1] == ['--check-binds']:
        return write_check(args[1:])
    if args[:1] == ['--models'] and len(args) > 1:
        return write_models(args[1:])
    if args[:1] == ['--list']:
        return write_list(args[1:])
    sys.exit(__doc__)


if __name__ == '__main__':
    sys.exit(main())
