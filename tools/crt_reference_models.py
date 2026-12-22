"""Writes the reference models of a title's C runtime functions (its recompiled code, through tools/ppc_model.py) for
xdk_crt_limit_bench: one header a function, from the addresses db/xdk.json gives for the title.

Usage: crt_reference_models.py <title> <out folder>
A pipeline listing several generated folders gives each function the folder that defines it; the header gives the
title's image base (ANY360_CRT_REF_IMAGE_BASE).
Nothing of the title is kept in the repository: the headers go to the build folder. Crackdown's list is FUNCTIONS
and CRACKDOWN_MORE; another title's is its entry in TITLE_FUNCTIONS (builds Crackdown does not have). For a function
whose native reads its build's table, the header also defines ANY360_CRT_REF_<KEY>_TABLE (tools/xdk_crt.py's
table_base on the title's instructions); for another title's pow, ANY360_CRT_REF_POW_BUILD (the build tools/xdk_crt.py
binds, the log it calls with it).
"""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# (header and namespace key, name in db/xdk.json)
FUNCTIONS = [
    ('memcpy', 'memcpy'), ('copy_forward', 'memcpy (plain forward copy)'), ('memmove', 'memmove'),
    ('memset', 'memset'), ('xmemcpy', 'XMemCpy'), ('xmemset', 'XMemSet'), ('strlen', 'strlen (loop of bytes)'),
    ('strcmp', 'strcmp (loop of bytes)'), ('wcslen', 'wcslen'), ('wcscmp', 'wcscmp'), ('wcscpy', 'wcscpy'),
    ('wcsncpy', 'wcsncpy'), ('strchr', 'strchr'), ('strrchr', 'strrchr'), ('strncmp', 'strncmp'),
    ('strncpy', 'strncpy'), ('strncat', 'strncat'), ('stricmp', '_stricmp'), ('strstr', 'strstr'),
    ('tolower', 'tolower'), ('toupper', 'toupper'), ('mbtowc', 'mbtowc'), ('finite', '_finite'),
    ('isnan', '_isnan'), ('sptype', '_sptype'), ('get_exp', '_get_exp'), ('set_exp', '_set_exp'),
    ('add_exp', '_add_exp'), ('sin', 'sin'), ('cos', 'cos'), ('asin', 'asin'), ('atan2', 'atan2'), ('pow', 'pow'),
    ('floor', 'floor'), ('ceil', 'ceil'), ('ultod', 'unsigned 64-bit to double'), ('memcpy_s', 'memcpy_s'),
    ('memmove_s', 'memmove_s'), ('wcsicmp', '_wcsicmp'), ('atoi', 'atoi'), ('strtol', 'strtol'),
    ('isdigit', 'isdigit'), ('atoi64', '_atoi64'),
]

CRACKDOWN_MORE = [('strlen_words', 'strlen (words)'), ('wcschr', 'wcschr'), ('wcsstr', 'wcsstr'),
                  ('asin_acos', 'asin / acos core')]
TITLE_FUNCTIONS = {'mirrorsedge': [('exp', 'exp'), ('asin_acos', 'asin / acos core'), ('floor_fsel', 'floor'),
                                   ('ceil_fsel', 'ceil'), ('wcsicmp', '_wcsicmp'), ('pow', 'pow')],
                   'simpsons': [('ultod_short', 'unsigned 64-bit to double'), ('pow', 'pow')],
                   'codbo': [('asin_acos', 'asin / acos core'), ('pow', 'pow')],
                   'fable2': [('pow', 'pow')], 'forza2': [('pow', 'pow')], 'svr2009': [('pow', 'pow')],
                   'gta4': [('pow', 'pow')], 'farcry3': [('pow', 'pow')], 'splitsecond': [('pow', 'pow')],
                   'burnoutparadise': [('pow', 'pow')]}
TABLES = {'asin_acos', 'exp'}

# The error reports of the checked functions (titles/<title>/crt_names.json): their models trap, the inputs never
# take them.
STUBBED = {'_invalid_parameter', '_errno'}
# The same two in the titles with no crt_names.json: _errno, then _invalid_parameter.
TITLE_STUBS = {'mirrorsedge': ['829EA9A0', '829EAB68']}


def generated_of(pipeline, root):
    """The generated folder of the pipeline that defines sub_<root> (a pipeline may list several)."""
    folders = pipeline['generated'] if isinstance(pipeline['generated'], list) else [pipeline['generated']]
    if len(folders) == 1:
        return folders[0]
    needle = 'sub_%s)' % root
    for folder in folders:
        for path in sorted(Path(folder).glob('*.cpp')):
            if path.name.endswith(('_init.cpp', '_register.cpp')):
                continue
            with open(path, encoding='utf-8', errors='replace') as f:
                if any(line.startswith(('DEFINE_REX_FUNC(', 'PPC_FUNC_IMPL(', 'REX_FUNC(')) and needle in line for line in f):
                    return folder
    raise SystemExit('crt_reference_models: sub_%s is in none of %s' % (root, folders))


def main():
    title, out = sys.argv[1], Path(sys.argv[2])
    pipeline = json.loads((ROOT / 'titles' / title / 'pipeline.json').read_text(encoding='utf-8'))
    entries = {e['name']: e for e in json.loads((ROOT / 'db' / 'xdk.json').read_text(encoding='utf-8'))}
    out.mkdir(parents=True, exist_ok=True)
    names_path = ROOT / 'titles' / title / 'crt_names.json'
    names = json.loads(names_path.read_text(encoding='utf-8')) if names_path.exists() else {}
    stubs = []
    for address, entry in names.items():
        if address.startswith('0x') and entry[0] in STUBBED:
            stubs += ['--stub', address[2:].upper()]
    for address in TITLE_STUBS.get(title, []):
        stubs += ['--stub', address]
    roots = []
    listed = FUNCTIONS + CRACKDOWN_MORE if title == 'crackdown' else TITLE_FUNCTIONS[title]
    for key, name in listed:
        address = entries[name]['titles'][title]
        root = address[2:].upper()
        subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py'), *stubs, generated_of(pipeline, root),
                        'crt_' + key, str(out / ('crt_ref_%s.h' % key)), root], check=True)
        roots.append((key, root))
    lines = ['// Generated by tools/crt_reference_models.py for %s: each function\'s recompiled root.' % title,
             '#pragma once', '']
    lines += ['#include "crt_ref_%s.h"' % key for key, _ in roots] + ['']
    lines.append('#define ANY360_CRT_REF_TITLE "%s"' % title)
    lines.append('#define ANY360_CRT_REF_IMAGE_BASE %su' % pipeline.get('image_base', '0x82000000'))
    lines += ['#define ANY360_CRT_REF_%s any360::xdk::reference::crt_%s::sub_%s' % (key.upper(), key, root)
              for key, root in roots]
    tabled = {int(root, 16): key for key, root in roots if key in TABLES}
    powed = {int(root, 16) for key, root in roots if key == 'pow'} if title != 'crackdown' else set()
    if tabled or powed:
        sys.path.insert(0, str(ROOT / 'tools'))
        import xdk_crt
        for address, body in xdk_crt.functions(generated_of(pipeline, roots[0][1])) if tabled else []:
            if address in tabled:
                lines.append('#define ANY360_CRT_REF_%s_TABLE 0x%08Xu' % (tabled[address].upper(), xdk_crt.table_base(body)))
        pow_root = '%08X' % next(iter(powed)) if powed else None
        for address, kind, b in xdk_crt.recognise(generated_of(pipeline, pow_root)) if powed else []:
            if kind == 'pow' and address in powed:
                lines.append('#define ANY360_CRT_REF_POW_BUILD 0x%08Xu, 0x%08Xu, 0x%08Xu, 0x%08Xu, 0u, 0x%08Xu, 0x%08Xu, 0x%08Xu, '
                             '0x%08Xu, 0x%08Xu, 0x%08Xu, 0x%08Xu, {%s}'
                             % (b['table'], b['zero'], b['one'], b['minus_one'], b['sixteenth'], b['two'], b['sixteen'],
                                b['y_limit'], b['huge'], b['nan'], b['integer_limit'],
                                ', '.join('0x%08Xu' % b['log'][r] for r in xdk_crt.POW_LOG_ROLES)))
    with open(out / "crt_reference_models.h", "w", encoding="utf-8", newline="\n") as f:
        f.write('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main()
