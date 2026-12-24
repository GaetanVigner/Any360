#!/usr/bin/env python3
"""A title's binding lines for XAudio's natives, found in its recompiled code (ReXGlue's generated C++), so that a
port binds them without reading the code by hand:

- XAudio's mix (any360/xdk/xaudio_mix.h): the function that calls KeRaiseIrqlToDpcLevel, reads the mix's bytes +25 and
  +26 and has vmaddfp; its lock (the lis / addi pair after the KeRaiseIrqlToDpcLevel call), the mix ramp it calls (the
  callee with four vmaddfp and no call), XMemSet (the callee that splats a byte, vspltb) and XMemSet's step global (its
  lis / lwz pair).
- How the build's recompiled code does vmaddfp: fused (one rounding: ReXGlue's Vmaddfp or a fused intrinsic) or split
  (simde_mm_add_ps of simde_mm_mul_ps), read from the mix's own vmaddfp.
- XAudio's I3DL2 reverb (any360/xdk/xaudio_i3dl2.h): the frame function (a frame of 17,600 to 18,100 bytes, ten stage
  calls), and
  its build (XAudioI3dl2Build) from the frame's and the stages' statements (registers renamed by first use, numbers
  masked: tools/test_xaudio_bindings.py), and its vmaddfp.

A fingerprint it does not know gives no line for that function (and says so): the lines are only written for what the
natives were proven bit-exact against.

usage: python -I tools/xaudio_bindings.py <title> [--generated <dir>] [--json]
  <title> a folder of titles/ (its pipeline.json or progress.json says where the generated code is).
Writes the lines (or, with --json, a JSON object) on stdout. A title of several modules ("generated" a list of folders)
gets each module's lines under a comment naming its folder (--json: "modules", one object a folder).

       python -I tools/xaudio_bindings.py --vmaddfp-form <title> <generated> <macro> <out.h> <address>...
Writes <out.h> defining <macro> as kFused or kSplit: the vmaddfp of the functions at <address>... in <generated> (the
build tests of layer/xdk/CMakeLists.txt, at build time). Fails, naming the title, when a function is not there, has
no vmaddfp, has a vmaddfp of neither form or both forms, or when the functions differ.

       python -I tools/xaudio_bindings.py --check-binds <target> <generated> <sources.txt> <source dir> [<stamp>]
Fails when an ANY360_XDK_BIND_XAUDIO_MIX, _MIX_RAMP or _I3DL2 line of the target's sources (one path a line in
<sources.txt>, relative to <source dir>) does not name the vmaddfp form of its function in <generated>, with the line to
use; writes <stamp> otherwise (layer/host/rexglue/cmake/xaudio_vmaddfp_check.cmake, in every title's build). A function
that <generated> does not have is only reported; with no generated code there is nothing to check.
"""
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import ppc_model  # noqa: E402

CALL = re.compile(r'// bl 0x([0-9a-f]{8})')
LIS = re.compile(r'// lis (r\d+),(-?\d+)')
ADDI = re.compile(r'// addi (r\d+),(r\d+),(-?\d+)')
LWZ = re.compile(r'// lwz (r\d+),(-?\d+)\((r\d+)\)')
STWU = re.compile(r'// stwu r1,-(\d+)\(r1\)')
NUMBER = re.compile(r'-?(0x[0-9a-fA-F]+|\d+)')
REGISTER = re.compile(r'\b([rfv])(\d+)\b')
COMMENT_OR_STRING = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.S)
DEFINE = re.compile(r'^[ \t]*#[ \t]*define\b(?:[^\n]*\\\n)*[^\n]*', re.M)
MADD_BIND = re.compile(r'\bANY360_XDK_BIND_XAUDIO_(?:MIX_RAMP|MIX|I3DL2)\s*\(([^()]*)\)')


def generated_dirs(title):
    """The title's generated folders, one a module."""
    for name in ('pipeline.json', 'progress.json'):
        path = ROOT / 'titles' / title / name
        if path.exists():
            data = json.loads(path.read_text(encoding='utf-8'))
            if data.get('generated'):
                return [data['generated']] if isinstance(data['generated'], str) else list(data['generated'])
    sys.exit('%s: no generated code named in titles/%s' % (title, title))


def text(found, address):
    return found[address]


def address_of(high, low):
    return ((int(high) << 16) + int(low)) & 0xFFFFFFFF


def pair_after(body, marker, second):
    """The address a lis / <second> pair forms after `marker` (the first such pair on one register)."""
    at = body.find(marker)
    if at < 0:
        return None
    his = {}
    for line in body[at:].splitlines():
        m = LIS.search(line)
        if m:
            his[m.group(1)] = m.group(2)
            continue
        m = second.search(line)
        if m:
            if second is ADDI and m.group(2) in his:
                return address_of(his[m.group(2)], m.group(3))
            if second is LWZ and m.group(3) in his:
                return address_of(his[m.group(3)], m.group(2))
    return None


def madd_forms(body):
    """The forms ('split', 'fused', 'unknown') of the statements under the body's vmaddfp comments."""
    forms = set()
    lines = body.splitlines()
    for i, line in enumerate(lines):
        if '// vmaddfp' not in line:
            continue
        statement = ''
        for following in lines[i + 1:i + 4]:
            if '//' in following.strip()[:2]:
                break
            statement += following
        if 'simde_mm_add_ps(simde_mm_mul_ps(' in statement:
            forms.add('split')
        elif 'vmaddfp(' in statement.lower() or 'fmadd' in statement:
            forms.add('fused')
        else:
            forms.add('unknown')
    return forms


def madd_of(body):
    """'split', 'fused' or None (no vmaddfp, an unknown statement, or both forms)."""
    forms = madd_forms(body)
    return forms.pop() if len(forms) == 1 and forms != {'unknown'} else None


def vmaddfp_form(title, found, addresses):
    """'kFused' or 'kSplit' for the functions at `addresses`; raises ValueError naming the title otherwise."""
    seen = {}
    for address in addresses:
        address = address.upper()
        if address not in found:
            raise ValueError('%s: sub_%s is not in its generated code' % (title, address))
        forms = madd_forms(text(found, address))
        if not forms:
            raise ValueError('%s: sub_%s has no vmaddfp' % (title, address))
        if 'unknown' in forms:
            raise ValueError('%s: sub_%s has a vmaddfp neither fused nor split' % (title, address))
        if len(forms) > 1:
            raise ValueError('%s: sub_%s has fused and split vmaddfp both' % (title, address))
        seen[address] = forms.pop()
    if len(set(seen.values())) != 1:
        raise ValueError('%s: the functions differ in their vmaddfp (%s)'
                         % (title, ', '.join('sub_%s %s' % kv for kv in seen.items())))
    return 'k' + next(iter(seen.values())).capitalize()


def write_vmaddfp_form(args):
    if len(args) < 5:
        sys.exit(__doc__)
    title, generated, macro, out = args[:4]
    try:
        form = vmaddfp_form(title, ppc_model.functions(generated), args[4:])
    except ValueError as e:
        sys.exit('xaudio_bindings: vmaddfp form of %s' % e)
    Path(out).parent.mkdir(parents=True, exist_ok=True)
    Path(out).write_text('// Written by tools/xaudio_bindings.py --vmaddfp-form from %s\'s generated code.\n'
                         '#pragma once\n#define %s %s\n' % (title, macro, form), encoding='utf-8')
    return 0


def madd_binds(source):
    """(line number, statement, address, form) of each XAudio binding that names a vmaddfp form in a C++ source."""
    def blank(m):
        return re.sub(r'[^\n]', ' ', m.group(0))
    code = DEFINE.sub(blank, COMMENT_OR_STRING.sub(blank, source))
    out = []
    for m in MADD_BIND.finditer(code):
        arguments = [a.strip() for a in m.group(1).split(',')]
        line = code.count('\n', 0, m.start()) + 1
        out.append((line, ' '.join(m.group(0).split()), arguments[0].upper(), arguments[-1]))
    return out


def functions_at(generated, addresses):
    """The functions at `addresses` in the generated folder, without indexing the files that have none of them."""
    left, ranges = set(addresses), {}
    for path in sorted(Path(generated).glob('*_recomp.*.cpp')):
        if not left:
            break
        data = path.read_bytes()
        if any(b'sub_%s)' % a.encode('ascii', 'replace') in data for a in left):
            ranges.update((a, r) for a, r in ppc_model._scan(str(path))[0].items() if a in left)
            left -= set(ranges)
    return ppc_model.Functions(ranges)


def check_binds(target, generated, sources):
    """(errors, notes, bindings checked) of the sources' vmaddfp forms against the generated folder's code."""
    skip, binds = Path(generated).resolve(), []
    for path in sources:
        if skip not in path.resolve().parents and path.is_file():
            binds += [(path,) + b for b in madd_binds(path.read_text(encoding='utf-8', errors='replace'))]
    if not binds or not any(Path(generated).glob('*_recomp.*.cpp')):
        return [], [], 0
    found = functions_at(generated, {b[3] for b in binds})
    errors, notes, checked = [], [], 0
    for path, line, statement, address, bound in binds:
        where = '%s:%d: ' % (path, line)
        if address not in found:
            notes.append('%s%s: sub_%s is not in %s, not checked' % (where, target, address, generated))
            continue
        checked += 1
        try:
            form = vmaddfp_form(target, found, [address])
        except ValueError as e:
            errors.append('%serror: %s: no vmaddfp form to bind it with (%s)' % (where, e, generated))
            continue
        if bound != form:
            errors.append('%serror: %s: sub_%s is bound %s, its generated code (%s) does vmaddfp %s. Use:\n  %s'
                          % (where, target, address, bound, generated, form,
                             re.sub(r'[^,]*\)$', ' %s)' % form, statement)))
    return errors, notes, checked


def write_check(args):
    if len(args) not in (4, 5):
        sys.exit(__doc__)
    target, generated, listed, source_dir = args[:4]
    names = [n.strip() for n in Path(listed).read_text(encoding='utf-8').splitlines()]
    errors, notes, checked = check_binds(target, generated, [Path(source_dir) / n for n in names if n])
    for note in notes:
        print(note)
    if errors:
        sys.exit('\n'.join(errors))
    print('xaudio_bindings: %s: %d vmaddfp form%s checked' % (target, checked, '' if checked == 1 else 's'))
    if len(args) == 5:
        Path(args[4]).write_text('%d\n' % checked, encoding='utf-8')
    return 0


def bodies(found, needles):
    """The addresses whose body has every needle (bytes), reading each generated file once."""
    by_path = {}
    for address in found:
        path, begin, end = found._ranges[address]
        by_path.setdefault(path, []).append((begin, end, address))
    hits = []
    for path, spans in by_path.items():
        data = Path(path).read_bytes()
        if not all(n in data for n in needles):
            continue
        for begin, end, address in spans:
            body = data[begin:end]
            if all(n in body for n in needles):
                hits.append(address)
    return sorted(hits)


def find_mix(found):
    mixes = []
    for address in bodies(found, [b'__imp__KeRaiseIrqlToDpcLevel', b'// vmaddfp', b'u32 + 26)', b'u32 + 25)']):
        body = text(found, address)
        callees = [c.upper() for c in CALL.findall(body)]
        ramp = [c for c in dict.fromkeys(callees) if c in found and text(found, c).count('// vmaddfp') == 4 and
                not CALL.search(text(found, c))]
        fill = [c for c in dict.fromkeys(callees) if c in found and '// vspltb' in text(found, c)]
        lock = pair_after(body, '__imp__KeRaiseIrqlToDpcLevel', ADDI)
        step = pair_after(text(found, fill[0]), 'DEFINE', LWZ) if len(fill) == 1 else None
        madd = madd_of(body)
        if len(ramp) == 1 and lock and step and madd in ('split', 'fused') and madd_of(text(found, ramp[0])) == madd:
            form = fingerprint(body)
            mixes.append({'mix': address, 'lock': '0x%08X' % lock, 'ramp': ramp[0], 'fill': fill[0],
                          'fill_step': '0x%08X' % step, 'madd': madd, 'form': form, 'proven': form in MIX_FORMS,
                          'ramp_bound': MIX_RAMP_FORMS.get(fingerprint(text(found, ramp[0])))})
    return mixes


# The mix's statements fingerprinted (fingerprint below) for each build the native is proven against
# (layer/xdk/tests/xdk_xaudio_mix_builds_tests.cpp), and the one ramp form the native ramp is proven against (the
# other builds' ramps differ in their statements and stay the title's own code: the mix native does their work).
MIX_FORMS = {
    '63e8b39cada4',  # crackdown, forza2
    '6680a9cf33a9',  # sonic06, tdu
    'ea7c60587986',  # simpsons
    '0a862906a1ba',  # fable2, svr2009
    'faeab78459ce',  # mirrorsedge
    '1054028bcd37',  # gta4
}
MIX_RAMP_FORMS = {
    '998385676ef6': 'A',  # crackdown, forza2, sonic06, tdu
    '3139a4a15bf9': 'B',  # fable2, svr2009
}


# XAudio's I3DL2 reverb: the frame's ten stage calls in address order, each stage's statements fingerprinted (registers,
# numbers and call targets masked) and the fingerprints of the builds the native is proven against
# (layer/xdk/tests/xdk_xaudio_i3dl2_builds_tests.cpp).
I3DL2_FRAMES = range(17600, 18100)
I3DL2_BUILDS = {
    # fable2, svr2009
    '76d629fff940:'
    '787d106231c8,919f55962dba,8e39567605c9,6803ad640c72,8e39567605c9,ed6c1af2b722,ed6c1af2b722,62c70506c44b,b48ec35c64d6,fce4f233d7cb': 'A',
    # crackdown, forza2
    'd6a986df3b40:'
    'a3db970ec4fd,b1424498af71,d8e5f930fdfb,a9617fd7f68c,d8e5f930fdfb,b76f66633e16,b76f66633e16,ca69cfbbb859,205462285556,09fdeeaf4d00': 'B',
    # simpsons
    'f928c06a2b4f:'
    '5e1c53de5434,b1424498af71,d8e5f930fdfb,a9617fd7f68c,d8e5f930fdfb,b76f66633e16,b76f66633e16,ca69cfbbb859,205462285556,6f3d01790a73': 'C',
    # tdu, sonic06
    '6cbcaf44ddeb:'
    '05b6879b5cbe,b1424498af71,e1429373acf3,a9617fd7f68c,e1429373acf3,b76f66633e16,b76f66633e16,ca69cfbbb859,205462285556,90dd30ebfcae': 'D',
    # mirrorsedge
    'e8aa1d263be1:'
    '787d106231c8,c201f2953e24,8e39567605c9,6803ad640c72,8e39567605c9,ed6c1af2b722,ed6c1af2b722,62c70506c44b,b48ec35c64d6,fce4f233d7cb': 'E',
    # gta4
    '8f62d95a565b:'
    'a028e2970885,0cf8ad9b0c7b,02218ed39b42,e4d7be0cff5a,02218ed39b42,f6ae3982bb45,f6ae3982bb45,ca2bea6e14b0,205462285556,93c69350ee62': 'E',
}


def fingerprint(body):
    """The asm comments' statements, each register renamed by its first use (the data flow and operand order kept,
    the allocation left out) and every number masked (offsets, constants' addresses, branch targets)."""
    lines, names = [], {}

    def rename(m):
        key = m.group(0)
        if key not in names:
            n, letters = sum(1 for k in names if k[0] == m.group(1)), ''
            while True:
                letters, n = chr(97 + n % 26) + letters, n // 26
                if not n:
                    break
            names[key] = m.group(1) + '_' + letters
        return names[key]

    for line in body.splitlines():
        line = line.strip()
        if not line.startswith('// ') or line.startswith('// bl '):
            continue
        lines.append(NUMBER.sub('N', REGISTER.sub(rename, line)))
    return hashlib.sha1('\n'.join(lines).encode('utf-8')).hexdigest()[:12]


def find_reverb(found):
    reverbs = []
    for address in bodies(found, [b'// stwu r1,-17']):
        body = text(found, address)
        frame = STWU.search(body)
        if not frame or int(frame.group(1)) not in I3DL2_FRAMES:
            continue
        stages = sorted(set(c.upper() for c in CALL.findall(body)) & set(found))
        if len(stages) < 10:
            continue
        prints = [fingerprint(text(found, s)) for s in stages]
        key = fingerprint(body) + ':' + ','.join(prints)
        reverbs.append({'reverb': address, 'stages': stages, 'fingerprint': key, 'build': I3DL2_BUILDS.get(key),
                        'madd': madd_of(body)})
    return reverbs


def lines_for(title, mixes, reverbs):
    out = []
    for m in mixes:
        if not m['proven']:
            out.append('// XAudio\'s mix at sub_%s: a form the native is not proven against (%s), not bound.'
                       % (m['mix'], m['form']))
            continue
        out.append('// XAudio\'s mix (xdk::XAudioMix): lock %s, XMemSet sub_%s steps by the global %s; vmaddfp %s.'
                   % (m['lock'], m['fill'], m['fill_step'], m['madd']))
        out.append('ANY360_XDK_BIND_XAUDIO_MIX(%s, %s, %s, k%s)' % (m['mix'], m['lock'], m['fill_step'],
                                                                     m['madd'].capitalize()))
        if m['ramp_bound']:
            out.append('// XAudio\'s mix ramp (xdk::XAudioMixRamp), the mix\'s callee: form %s.' % m['ramp_bound'])
            out.append('ANY360_XDK_BIND_XAUDIO_MIX_RAMP(%s, k%s, k%s)'
                       % (m['ramp'], m['ramp_bound'], m['madd'].capitalize()))
        else:
            out.append('// The mix ramp sub_%s has another form than the native ramp\'s: left to its own code.'
                       % m['ramp'])
    for r in reverbs:
        if r['build'] and r['madd']:
            out.append('// XAudio\'s I3DL2 reverb (xdk::XAudioI3dl2Reverb), build %s; vmaddfp %s.' % (r['build'], r['madd']))
            out.append('ANY360_XDK_BIND_XAUDIO_I3DL2(%s, k%s, k%s)' % (r['reverb'], r['build'], r['madd'].capitalize()))
        else:
            out.append('// XAudio\'s I3DL2 reverb at sub_%s: a build the native is not proven against, not bound.'
                       % r['reverb'])
    if not mixes:
        out.append('// XAudio\'s mix: not found (or its form is not one the native is proven against).')
    return out


def render(title, modules, as_json):
    """The output for (generated folder, its function count, mixes, reverbs) of each module."""
    if len(modules) == 1:
        _, _, mixes, reverbs = modules[0]
        return (json.dumps({'title': title, 'mix': mixes, 'i3dl2': reverbs}, indent=1) if as_json else
                '\n'.join(lines_for(title, mixes, reverbs)))
    if as_json:
        return json.dumps({'title': title, 'modules': [{'generated': folder, 'mix': mixes, 'i3dl2': reverbs}
                                                       for folder, _, mixes, reverbs in modules]}, indent=1)
    out = []
    for folder, count, mixes, reverbs in modules:
        out.append('// Module %s (%s):' % (Path(folder).name, folder))
        out += lines_for(title, mixes, reverbs) if count else ['// No generated code here.']
    return '\n'.join(out)


def main(argv):
    args = list(argv)
    if args[:1] == ['--vmaddfp-form']:
        return write_vmaddfp_form(args[1:])
    if args[:1] == ['--check-binds']:
        return write_check(args[1:])
    as_json = '--json' in args
    if as_json:
        args.remove('--json')
    generated = None
    if '--generated' in args:
        i = args.index('--generated')
        generated = args[i + 1]
        del args[i:i + 2]
    if len(args) != 1:
        sys.exit(__doc__)
    title = args[0]
    modules = []
    for folder in [generated] if generated else generated_dirs(title):
        found = ppc_model.functions(folder)
        modules.append((folder, len(found), find_mix(found), find_reverb(found)))
    print(render(title, modules, as_json))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
