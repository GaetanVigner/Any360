"""Writes the reference models of a title's C runtime functions (its recompiled code, through tools/ppc_model.py) for
xdk_crt_limit_bench: one header a function, from the addresses db/xdk.json gives for the title.

Usage: crt_reference_models.py <title> <out folder>
A pipeline listing several generated folders gives each function the folder that defines it; a title with no
pipeline.json is read from its progress.json; the header gives the title's image base (ANY360_CRT_REF_IMAGE_BASE).
Nothing of the title is kept in the repository: the headers go to the build folder. Crackdown's list is FUNCTIONS
and CRACKDOWN_MORE; another title's is its entry in TITLE_FUNCTIONS (builds Crackdown does not have, or the title's
own copies of the functions it is to bind). For a function
whose native reads its build's table, the header also defines ANY360_CRT_REF_<KEY>_TABLE (tools/xdk_crt.py's
table_base on the title's instructions); for another title's pow, ANY360_CRT_REF_POW_BUILD (the build tools/xdk_crt.py
binds, the log it calls with it); for another title's sin and cos, ANY360_CRT_REF_TRIG_BUILD (trig_build on both); for another title's strtol, ANY360_CRT_REF_LOCALE_POINTER (the word its core loads
the current locale's info from, tools/xdk_crt.py's locale_pointer on the core the entry branches to).
"""
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# (header and namespace key, name in db/xdk.json[, the address where the title's own is not in the database])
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
                                   ('ceil_fsel', 'ceil'), ('wcsicmp_unchecked', '_wcsicmp'), ('pow', 'pow'),
                                   ('tolower', 'tolower', '0x829E7BA8'), ('memcpy', 'memcpy', '0x829E37C0')],
                   'simpsons': [('mbtowc', 'mbtowc', '0x82A5A5F0'), ('ultod_short', 'unsigned 64-bit to double'), ('pow', 'pow'),
                                ('memmove_s', 'memmove_s', '0x82A44248')],
                   'codbo': [('mbtowc', 'mbtowc', '0x82609B58'), ('asin_acos', 'asin / acos core'), ('pow', 'pow'),
                             ('copy_forward', 'memcpy (plain forward copy)', '0x825F8EC8'),
                             ('memmove', 'memmove', '0x825F8550'), ('strncmp', 'strncmp', '0x825F9A20'),
                             ('tolower', 'tolower', '0x825F87D0')],
                   'fable2': [('mbtowc', 'mbtowc', '0x82CB81C8'), ('pow', 'pow'), ('finite', '_finite'), ('isnan', '_isnan'), ('get_exp', '_get_exp'),
                              ('floor_fsel', 'floor'), ('ceil_fsel', 'ceil'), ('strncpy', 'strncpy'),
                              ('wcscpy', 'wcscpy'), ('wcslen', 'wcslen'), ('strtol', 'strtol'), ('atoi', 'atoi'),
                              ('get_last_error', 'GetLastError'), ('set_last_error', 'SetLastError'),
                              ('tolower', 'tolower', '0x821EE9E8'),
                              ('ctype_103', 'isalpha', '0x82CA6AB0'), ('ctype_2', 'islower', '0x82CA6AF0'),
                              ('ctype_4', 'isdigit', '0x82CA6B10'), ('ctype_80', 'isxdigit', '0x82CA6B30'),
                              ('ctype_8', 'isspace', '0x82CA6B50')],
                   'forza2': [('mbtowc', 'mbtowc', '0x82424ED8'), ('pow', 'pow'), ('copy_forward', 'memcpy (plain forward copy)', '0x82413A40')],
                   'svr2009': [('mbtowc', 'mbtowc', '0x8258F980'), ('pow', 'pow'), ('memmove', 'memmove'), ('xmemcpy', 'XMemCpy'), ('xmemset', 'XMemSet'),
                               ('tolower', 'tolower', '0x8257E9C0'),
                               ('copy_forward', 'memcpy (plain forward copy)', '0x8257BCA8'), ('sin', 'sin'), ('cos', 'cos')],
                   'gta4': [('mbtowc', 'mbtowc', '0x8299C248'), ('pow', 'pow'), ('memset', 'memset', '0x8298EB90'), ('strstr', 'strstr', '0x8298EE20'),
                            ('strncmp', 'strncmp', '0x82990020'), ('stricmp', '_stricmp', '0x8298F040')],
                   'farcry3': [('mbtowc', 'mbtowc', '0x83625210'), ('pow', 'pow'), ('strncpy', 'strncpy'), ('finite', '_finite'), ('tolower', 'tolower'),
                               ('xmemcpy', 'XMemCpy'), ('xmemset', 'XMemSet'), ('sin', 'sin'), ('cos', 'cos')],
                   'splitsecond': [('mbtowc', 'mbtowc', '0x888CEDC8'), ('pow', 'pow'), ('tolower', 'tolower', '0x888C0580'),
                                   ('tolower_second', 'tolower', '0x980CF9E8')],
                   'burnoutparadise': [('mbtowc', 'mbtowc', '0x88870BC0'), ('pow', 'pow'), ('strstr', 'strstr', '0x8278EC08'),
                                       ('strncmp', 'strncmp', '0x8278ED90'), ('memmove', 'memmove', '0x8278EDE0')],
                   'sonic06': [('pow', 'pow'), ('copy_forward', 'memcpy (plain forward copy)', '0x826DFAA0'),
                               ('memmove', 'memmove', '0x826DE940'), ('memset', 'memset', '0x826DFD40'),
                               ('memcpy', 'memcpy', '0x826DF680')],
                   'nfsmw': [('copy_forward', 'memcpy (plain forward copy)', '0x826BDFC0'), ('memset', 'memset', '0x826BE420')],
                   'tdu': [('pow', 'pow'), ('strlen', 'strlen (loop of bytes)', '0x82545950'),
                           ('strcmp', 'strcmp (loop of bytes)', '0x82545700')]}
TABLES = {'asin_acos', 'exp'}
# A title whose list proves its own copies of functions another title's bench already names: its lines are named with
# this after the function's (ANY360_CRT_REF_NAME_SUFFIX), so docs/perf/FUNCTIONS.md keeps both.
NAME_SUFFIX = {'fable2': ' (Fable II)', 'svr2009': ' (SvR 2009)', 'farcry3': ' (Far Cry 3)', 'forza2': ' (Forza 2)',
               'sonic06': ' (Sonic 06)', 'gta4': ' (GTA IV)', 'nfsmw': ' (NFS Most Wanted)', 'codbo': ' (Black Ops)',
               'burnoutparadise': ' (Burnout Paradise)', 'splitsecond': ' (Split/Second)', 'tdu': ' (TDU)'}
# The static locale info the title's character class functions read (the bind's own: a wrong one fails the check).
CTYPE_LOCALE = {'fable2': '0x832EF288'}
# The functions whose reports the bench counts: their two report callees are external calls, not traps.
REPORTED = {'memmove_s'}

# The error reports of the checked functions (titles/<title>/crt_names.json): their models trap, the inputs never
# take them.
STUBBED = {'_invalid_parameter', '_errno'}
# The same two in the titles with no crt_names.json: _errno, then _invalid_parameter.
TITLE_STUBS = {'mirrorsedge': ['829EA9A0', '829EAB68'], 'fable2': ['82CAB770', '82CAB630']}


def trig_build(body, table_of):
    """CrtTrigBuild's fields from the instructions of sin or cos: the table, the two doubles loaded through another
    lis (the polynomial's 1, then the value past the range), then what is stored below r1: f30 and f31 saved or not, and
    sin's |x| and quadrant (cos stores its quadrant alone, at r1 - 16: the two offsets None)."""
    high, pool, saves, stores = {}, [], False, []
    for ins, _ in body:
        m = re.match(r'^lis (r\d+),(-?\d+)$', ins)
        if m:
            high[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = re.match(r'^addi (r\d+),', ins)
        if m:
            high.pop(m.group(1), None)
        m = re.match(r'^lfd f\d+,(-?\d+)\((r\d+)\)$', ins)
        if m and m.group(2) in high:
            pool.append((high[m.group(2)] + int(m.group(1))) & 0xFFFFFFFF)
        m = re.match(r'^stfd (f\d+),-(\d+)\(r1\)$', ins)
        if m and m.group(1) in ('f30', 'f31'):
            if m.groups() not in (('f30', '16'), ('f31', '8')):
                raise SystemExit('crt_reference_models: sin / cos saves %s at r1 - %s: no known build' % m.groups())
            saves = True
        elif m:
            stores.append(int(m.group(2)))
    if len(pool) != 2 or not (len(stores) == 2 or stores == [16]):
        raise SystemExit('crt_reference_models: sin / cos: no known build (constants %s, stores %s)' % (pool, stores))
    return table_of(body), pool[0], pool[1], saves, stores if len(stores) == 2 else None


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


def class_table_loaded(image, base, locale):
    """Whether the check's image holds the locale's class table pointer (locale + 200) and the 16-bit entries a
    character from -512 to 65535 reads through it: a function of another module (its image not loaded) is left out."""
    size = image.stat().st_size
    if not (base <= locale + 200 and locale + 204 <= base + size):
        return False
    with open(image, 'rb') as f:
        f.seek(locale + 200 - base)
        table = int.from_bytes(f.read(4), 'big')
    return base <= table - 1024 and table + 2 * 0x10000 <= base + size


def ctype_models(title, pipeline, out, stubs):
    """Every character class function tools/xdk_crt.py binds in the title (each generated folder) whose class table
    is in the check's image: one model header of them all, and ANY360_CRT_REF_CTYPES(X), X(model, locale, mask,
    address) for each. Fable II's are listed by hand."""
    image = Path(pipeline.get('image', ''))
    if title in CTYPE_LOCALE or not pipeline.get('image') or not image.is_file():
        return []
    base = pipeline.get('image_base', '0x82000000')
    base = int(base, 16) if isinstance(base, str) else int(base)
    sys.path.insert(0, str(ROOT / 'tools'))
    import xdk_crt
    folders = pipeline['generated'] if isinstance(pipeline['generated'], list) else [pipeline['generated']]
    lines, entries = [], []
    for n, folder in enumerate(folders):
        found = sorted((a, b['locale'], b['mask']) for a, kind, b in xdk_crt.recognise(folder)
                       if kind == 'ctype' and class_table_loaded(image, base, b['locale']))
        if not found:
            continue
        key = 'ctypes_%d' % n
        subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py'), *stubs, folder, 'crt_' + key,
                        str(out / ('crt_ref_%s.h' % key)), *('%08X' % a for a, _, _ in found)], check=True)
        lines.append('#include "crt_ref_%s.h"' % key)
        entries += ['X(any360::xdk::reference::crt_%s::sub_%08X, 0x%08Xu, 0x%Xu, "%08X")' % (key, a, locale, mask, a)
                    for a, locale, mask in found]
    if entries:
        lines.append('#define ANY360_CRT_REF_CTYPES(X) ' + ' '.join(entries))
    return lines


def main():
    title, out = sys.argv[1], Path(sys.argv[2])
    config = ROOT / 'titles' / title / 'pipeline.json'
    if not config.exists():
        config = ROOT / 'titles' / title / 'progress.json'
    pipeline = json.loads(config.read_text(encoding='utf-8'))
    entries = {e['name']: e for e in json.loads((ROOT / 'db' / 'xdk.json').read_text(encoding='utf-8'))}
    out.mkdir(parents=True, exist_ok=True)
    names_path = ROOT / 'titles' / title / 'crt_names.json'
    names = json.loads(names_path.read_text(encoding='utf-8')) if names_path.exists() else {}
    stubs, errno = [], None
    for address, entry in names.items():
        if address.startswith('0x') and entry[0] in STUBBED:
            stubs += ['--stub', address[2:].upper()]
            errno = address[2:].upper() if entry[0] == '_errno' else errno
    for address in TITLE_STUBS.get(title, []):
        stubs += ['--stub', address]
    roots = []
    listed = FUNCTIONS + CRACKDOWN_MORE if title == 'crackdown' else TITLE_FUNCTIONS[title]
    for key, name, *own in listed:
        address = own[0] if own else entries[name]['titles'][title]
        root = address[2:].upper()
        reports = ['--external' if s == '--stub' else s for s in stubs] if key in REPORTED else stubs
        subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py'), *reports, generated_of(pipeline, root),
                        'crt_' + key, str(out / ('crt_ref_%s.h' % key)), root], check=True)
        roots.append((key, root))
    lines = ['// Generated by tools/crt_reference_models.py for %s: each function\'s recompiled root.' % title,
             '#pragma once', '']
    lines += ['#include "crt_ref_%s.h"' % key for key, _ in roots] + ['']
    lines.append('#define ANY360_CRT_REF_TITLE "%s"' % title)
    if title in NAME_SUFFIX:
        lines.append('#define ANY360_CRT_REF_NAME_SUFFIX "%s"' % NAME_SUFFIX[title])
    lines.append('#define ANY360_CRT_REF_IMAGE_BASE %su' % pipeline.get('image_base', '0x82000000'))
    if any(key in REPORTED for key, _ in roots):
        lines.append('#define ANY360_CRT_REF_ERRNO 0x%su' % errno)
    if title in CTYPE_LOCALE:
        lines.append('#define ANY360_CRT_REF_CTYPE_LOCALE %su' % CTYPE_LOCALE[title])
    lines += ['#define ANY360_CRT_REF_%s any360::xdk::reference::crt_%s::sub_%s' % (key.upper(), key, root)
              for key, root in roots]
    tabled = {int(root, 16): key for key, root in roots if key in TABLES}
    powed = {int(root, 16) for key, root in roots if key == 'pow'} if title != 'crackdown' else set()
    trig = {int(root, 16): key for key, root in roots if key in ('sin', 'cos')} if title != 'crackdown' else {}
    entry = int(dict(roots)['strtol'], 16) if title != 'crackdown' and 'strtol' in dict(roots) else None
    if tabled or powed or trig or entry is not None:
        sys.path.insert(0, str(ROOT / 'tools'))
        import xdk_crt
        core, trigs = None, {}
        for address, body in xdk_crt.functions(generated_of(pipeline, roots[0][1])):
            if address in tabled:
                lines.append('#define ANY360_CRT_REF_%s_TABLE 0x%08Xu' % (tabled[address].upper(), xdk_crt.table_base(body)))
            if address in trig:
                trigs[trig[address]] = trig_build(body, xdk_crt.table_base)
            if address == entry:
                core = xdk_crt.wrapper_moves(body)[0]
        if trigs:
            if trigs['sin'][:4] != trigs['cos'][:4]:
                raise SystemExit('crt_reference_models: sin and cos of two builds: %s' % trigs)
            table, one, big, saves, (value, quadrant) = trigs['sin']
            lines.append('#define ANY360_CRT_REF_TRIG_BUILD 0x%08Xu, 0x%08Xu, 0x%08Xu, %du, %du, %s'
                         % (table, one, big, value, quadrant, 'true' if saves else 'false'))
        if entry is not None:
            body = next(b for a, b in xdk_crt.functions(generated_of(pipeline, roots[0][1])) if a == core)
            lines.append('#define ANY360_CRT_REF_LOCALE_POINTER 0x%08Xu' % xdk_crt.locale_pointer(body))
        pow_root = '%08X' % next(iter(powed)) if powed else None
        for address, kind, b in xdk_crt.recognise(generated_of(pipeline, pow_root)) if powed else []:
            if kind == 'pow' and address in powed:
                lines.append('#define ANY360_CRT_REF_POW_BUILD 0x%08Xu, 0x%08Xu, 0x%08Xu, 0x%08Xu, 0u, 0x%08Xu, 0x%08Xu, 0x%08Xu, '
                             '0x%08Xu, 0x%08Xu, 0x%08Xu, 0x%08Xu, {%s}'
                             % (b['table'], b['zero'], b['one'], b['minus_one'], b['sixteenth'], b['two'], b['sixteen'],
                                b['y_limit'], b['huge'], b['nan'], b['integer_limit'],
                                ', '.join('0x%08Xu' % b['log'][r] for r in xdk_crt.POW_LOG_ROLES)))
    lines += ctype_models(title, pipeline, out, stubs)
    with open(out / "crt_reference_models.h", "w", encoding="utf-8", newline="\n") as f:
        f.write('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main()
