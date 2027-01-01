#!/usr/bin/env python3
"""Writes the reference models (tools/ppc_model.py) of one library function of every title that has it, for the program
that compares its native with the titles' own code: a header a generated folder on this machine, and xdk_<name>_models.h
listing the functions and the titles whose generated code is here. The functions are found by their instructions, the
builds tools/xdk_crt_signatures.json knows. Nothing of a title is kept in the repository: the headers go to the build
folder.

  crt_qsort    qsort                      xdk_crt_qsort_tests, xdk_crt_qsort_bench
  xapi_clock   QueryPerformanceCounter    xdk_xapi_clock_tests
  xapi_kernel  tools/xapi_kernel.py's     xdk_xapi_kernel_tests, xdk_xapi_kernel_bench
  lzma_decode  LzmaDec_DecodeReal         xdk_lzma_decode_tests, xdk_lzma_decode_bench
  lua_gc       luaC_step and its callees  xdk_lua_gc_tests, xdk_lua_gc_bench
  xapi_text    MultiByteToWideChar        xdk_xapi_text_tests, xdk_xapi_text_bench
A callee of such a function is not modelled: its model calls ANY360_PPC_MODEL_EXTERNAL, which the program defines
(xapi_kernel's are: its shapes hold them).

Usage: xdk_title_models.py <name> <out folder> [<title> ...]   (no title: every title of titles/; one title: its part
                                                                only, for --join)
       xdk_title_models.py --join <name> <out folder> <title> ...
Standard library only, Python 3.8.
"""
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import ppc_model  # noqa: E402
import xapi_kernel  # noqa: E402
import xapi_text  # noqa: E402
import xdk_crt  # noqa: E402
from d3d_texture_models import folders  # noqa: E402

# By name: the text a file must hold, and each kind of xdk_crt_signatures.json with its row's flag.
SETS = {'crt_qsort': (b'// stwu r1,-416(r1)', {'qsort': 0}),
        'xapi_clock': (b'// mftb ', {'QueryPerformanceCounter': 1, 'QueryPerformanceCounter (once)': 0}),
        'lzma_decode': (b'// lhz r7,1606(r27)', {'LzmaDec_DecodeReal': 0}),
        'xapi_text': (b'// cmplwi cr6,r3,65001', {}),
        'lua_gc': (b'// addi r11,r11,-1024', {
            'luaC_step': 0, 'singlestep': 1, 'propagatemark': 2, 'traversetable': 3, 'traverseproto': 4, 'traverseclosure': 5, 'traversestack': 6,
            'reallymarkobject': 7, 'sweeplist': 8, 'luaT_gettm': 9, 'luaH_getstr': 10, 'strchr': 11})}
# Where one of them is found, the others are in any file of the folder.
SPREAD = {'lua_gc'}
# The signatures of functions no port binds yet: xdk_crt_signatures.json's are bound where they are found.
UNBOUND = {'lzma_decode': {'functions': [
    {'kind': 'LzmaDec_DecodeReal', 'length': 873,
     'sha256': 'e7961e0bb74d8b6b494e8e84518b7c14cd09e01bd71333226910c0cf34a0a395'}]},
           'lua_gc': {'functions': [
    {'kind': 'luaC_step', 'length': 47,
     'sha256': '1b44ca7c20eb1b7ea0a82a1f2274237100b1761d0b8f3db0172694cf44d5396e'},
    {'kind': 'singlestep', 'length': 110,
     'sha256': '4a360e778de4576b6cc4d85be24442f71fbaee0a058c265a40521dbdd06ef872'},
    {'kind': 'propagatemark', 'length': 92,
     'sha256': 'a5d10c280a9d8035e4e74eed19be314ab2fb44b5b575e7056a661bbc5343b471'},
    {'kind': 'traversetable', 'length': 132,
     'sha256': '8010d8dea64b547c85eeff2b14cd51fc4b62f5ab49cd3459c8eff5068a13995d'},
    {'kind': 'traverseproto', 'length': 96,
     'sha256': 'c392ebb2354447225edc042bbc3fe49190baf41dc27ddac94245d7445cbb933e'},
    {'kind': 'traverseclosure', 'length': 59,
     'sha256': '32e947f92899ba76d93f2f4c7515d842a256e430b5dfbbf882b1450ae2e86dba'},
    {'kind': 'traversestack', 'length': 85,
     'sha256': 'bf4479e8c50f935f0db92cda13838d4c9e832efdf064ba088fa4307d30dea72e'},
    {'kind': 'reallymarkobject', 'length': 81,
     'sha256': '837369ababf7708fcb928ad37e61ba208b134f843fb1a1fb69577b53b533095b'},
    {'kind': 'sweeplist', 'length': 91,
     'sha256': '73ee48434e777888e2bab51c41f0c3d57d2437de3645be893d2802fac1099479'},
    {'kind': 'luaT_gettm', 'length': 24,
     'sha256': '22bf55aa0880aa5713f9a7006c2ea8037aec75c0f7e1c4b935ef1113d7de247f'},
    {'kind': 'luaH_getstr', 'length': 21,
     'sha256': 'dfced5dc469dc139afe475c10aa3ee17fa06c7efafd22fd233a746d51133c7f9'},
    {'kind': 'strchr', 'length': 15,
     'sha256': 'a14045b16322d757e92cfb8813fd749da7d73e8ef8526d52310bacfc066bbe22'}]}}


def find(generated, name, signatures=None, everywhere=False):
    """[(address, kind)] of the functions of `name` in a generated folder."""
    having, kinds = SETS[name]
    known = {s['sha256']: s['kind'] for s in (signatures or xdk_crt.load_signatures())['functions'] if s['kind'] in kinds}
    lengths = {s['length'] for s in (signatures or xdk_crt.load_signatures())['functions'] if s['kind'] in kinds}
    out = []
    for address, body in xdk_crt.functions(generated, None if everywhere else having):
        if len(body) in lengths:
            kind = known.get(xdk_crt.digest(xdk_crt.normalize(address, body)))
            if kind:
                out.append((address, kind))
    return find(generated, name, signatures, True) if out and name in SPREAD and not everywhere else sorted(out)


def render(name, includes, rows, here):
    return '\n'.join([
        '// Generated by tools/xdk_title_models.py: the titles\' functions as their recompiled code runs them',
        '// (any360/xdk/ppc_model.h). Do not edit.', '#pragma once', ''] + includes + [
        '', 'struct TitleModel {',
        '  const char* title;',
        '  const char* module;',
        '  uint32_t address;',
        '  int flag;',
        '  void (*run)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);',
        '};',
        'inline const TitleModel kTitleModels[] = {'] + rows + [
        '    {nullptr, nullptr, 0, 0, nullptr},', '};',
        '// The titles whose generated code is on this machine.',
        'inline const char* const kTitlesHere[] = {%snullptr};' % ''.join('"%s", ' % t for t in here), ''])


def title_part(name, title, out):
    """One title's headers, and their include lines and rows in xdk_<name>_part_<title>.json."""
    part = {'here': False, 'includes': [], 'rows': []}
    for folder in folders(title):
        part['here'] = True
        own = name == 'xapi_kernel'
        functions = ppc_model.functions(str(folder)) if own else None
        if name == 'xapi_text':
            found = [(a, table) for a, _, table in xapi_text.find(folder)]
        else:
            found = xapi_kernel.find(functions) if own else find(folder, name, UNBOUND.get(name))
        if not found:
            continue
        space = 'title_%s_%s_%s' % (name, title, re.sub(r'\W', '_', folder.name))
        header = 'xdk_%s_model_%s_%s.h' % (name, title, folder.name)
        functions = functions or ppc_model.functions(str(folder))
        roots = ['%08X' % a for a, _ in found]
        # xapi_text's converter is modelled with the function that calls it.
        callees = [] if own or name == 'xapi_text' else sorted({c for r in roots
                                          for c in re.findall(r'\bsub_([0-9A-F]{8})\(ctx, base\)', functions[r])}
                                         - set(roots))
        subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py')] +
                       [v for c in callees for v in ('--external', c)] +
                       [str(folder), space, str(out / header)] + roots, check=True)
        part['includes'].append('#include "%s"' % header)
        # xapi_text's flag is the address of its build's table.
        flag = (lambda kind: 'int(0x%08Xu)' % kind) if name == 'xapi_text' else (
            lambda kind: str(xapi_kernel.NAMES.index(kind) if own else SETS[name][1][kind]))
        part['rows'] += ['    {"%s", "%s", 0x%08Xu, %s, &any360::xdk::reference::%s::sub_%08X},'
                         % (title, folder.name, a, flag(kind), space, a) for a, kind in found]
    part_file(name, title, out).write_text(json.dumps(part), encoding='utf-8')


def part_file(name, title, out):
    return out / ('xdk_%s_part_%s.json' % (name, title))


def join(name, titles, out):
    parts = {t: json.loads(part_file(name, t, out).read_text(encoding='utf-8')) for t in titles}
    text = render(name, [i for p in parts.values() for i in p['includes']], [r for p in parts.values() for r in p['rows']],
                  [t for t, p in parts.items() if p['here']])
    (out / ('xdk_%s_models.h' % name)).write_text(text, encoding='utf-8')


def main(argv):
    only_join = argv[:1] == ['--join']
    name, out, *titles = argv[1:] if only_join else argv
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    single = len(titles) == 1 and not only_join
    titles = titles or sorted(p.name for p in (ROOT / 'titles').iterdir() if p.is_dir())
    if not only_join:
        for title in titles:
            title_part(name, title, out)
    if not single:
        join(name, titles, out)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
