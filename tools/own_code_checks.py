#!/usr/bin/env python3
"""The rows of a title's own-code check (layer/xdk/tests/xdk_own_code_tests.cpp, xdk_own_code_tests_<title>): every C
runtime, XAPI and XAudio fill address the title binds, or is about to, with the title's recompiled function as a model
(tools/ppc_model.py) and the native its bind runs.

The addresses of a title come from, each kept with the source that gave it:
  automatic   tools/xdk_crt.py's recognition of the generated code (what any360_bind_xdk_crt binds)
  bind        the port's own sources (port_src of titles/<title>/pipeline.json or progress.json): its bind lines
  candidate   titles/<title>/own_code.json, bind lines a port asks a proof for before it binds them:
              {"candidates": {"0x<address>": ["<handler>", "<parameter>"]}}; its "r3_left" gives the functions called
              through a pointer that return after a call whose r3 nobody reads (tools/r3_reading.py), each with why the
              r3 they set on other paths is no result
  bench       the functions tools/crt_reference_models.py models for the title's xdk_crt_limit_bench
The same address with the same handler and parameter is one row; with two different ones, two rows.

A row's native gets the bind's own parameter (a table, a step's address, a size), read from the port's source; only a
bench address with none has it read from the title's code.

An address no row can be made for is listed with the reason: a "not proven" line of the program and of own_code.txt; or
with the other program that compares it, when layer/xdk/CMakeLists.txt registers one for it.

Every two-way branch of the models is counted (own_code::Took): the paths of a row are the branches of its function and
of the functions it calls that are no row of their own. tools/own_code_unreached.json names the outcomes no input can
take, by the function's instructions (xdk_crt.py's normalized digest), each with its reason.

usage: python -I tools/own_code_checks.py <title> <out folder>     writes own_code_models.h, own_code_rows.h, own_code.txt
       python -I tools/own_code_checks.py <title> --list           prints the rows and the addresses not proven
Standard library only, Python 3.8.
"""
import contextlib
import io
import json
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import crt_reference_models as bench  # noqa: E402
import ppc_model  # noqa: E402
import r3_reading  # noqa: E402
import xdk_crt  # noqa: E402
import xdk_d3d_wait  # noqa: E402

UNREACHED = Path(__file__).resolve().parent / 'own_code_unreached.json'
BIND = re.compile(r'\b([A-Z][A-Z0-9_]*_BIND(?:_[A-Z0-9_]+)?)\(\s*(?:0x)?([0-9A-Fa-f]{8})\s*,\s*')
LIBRARY = re.compile(r'^(?:Crt|Xapi|XMem|XAudio|Png|Zlib)[A-Z]\w*$')
# The D3dState kinds the program has inputs for, in a bind line: D3dState<...::Kind>, or MACRO(Kind) where the port
# defines MACRO as that.
STATE_KINDS = ('FlushCpuRange', 'FormatBlock')
STATE = re.compile(r'^D3dState<\s*(?:[\w:]*::)?(%s)\s*>' % '|'.join(STATE_KINDS))
STATE_MACRO = re.compile(r'#\s*define\s+(\w+)\((\w+)\)\s+(?:[\w:]*::)?D3dState<[\w:]*::\2>')

# Each handler of any360/host/xdk_natives.h the program has inputs for: its parameter's kind.
#   None    no parameter
#   'build' a structure of addresses in the title's image, written as its initializer
#   'step'  the address of a word of the image
#   'count' a number
#   'wait'  the GPU wait step's form, read from its code (wait_form)
HANDLERS = {name: None for name in (
    'CrtMemcpy', 'CrtCopyForward', 'CrtMemset', 'CrtMemmove', 'CrtMemcpySNative', 'CrtMemmoveSNative', 'CrtWcslen',
    'CrtStrchr', 'CrtStrrchr', 'CrtStrncmp', 'CrtStrncpy', 'CrtWcsncpy', 'CrtWcscpy', 'CrtStrncat', 'CrtWcscmp',
    'CrtStrlen', 'CrtStrcmp', 'CrtStricmp', 'CrtStrstr', 'CrtMbtowc', 'CrtTolower', 'CrtToupper', 'CrtFinite',
    'CrtIsnan', 'CrtSptype', 'CrtGetExp', 'CrtSetExp', 'CrtAddExp', 'CrtFloorNative', 'CrtCeilNative',
    'CrtUint64ToDoubleNative', 'CrtWcsicmpNative', 'CrtWcsicmpUncheckedNative', 'CrtStrlenWordsNative',
    'CrtWcschrNative', 'CrtWcsstrNative', 'XapiGetLastError', 'XapiSetLastError', 'PngReadFilterRow',
    'ZlibInflateFast', *STATE_KINDS)}
HANDLERS.update({name: 'build' for name in (
    'CrtCtypeNative', 'CrtParseNative', 'CrtPowNative', 'CrtPow', 'CrtAsinAcosNative', 'CrtAsinAcosMergedNative',
    'CrtExpNative', 'CrtSin', 'CrtCos', 'CrtAsin', 'CrtAtan2')})
HANDLERS.update({'XMemCpy': 'step', 'XMemSet': 'step', 'XAudioFill': 'count', 'D3dGpuWaitStep': 'wait'})

# Handlers of these libraries the program has no inputs for: what is missing. An address registered with one of the
# programs below (layer/xdk/CMakeLists.txt) is listed as proven there instead.
ELSEWHERE = {
    'XMemCreateDecompressionContext': 'calls the title\'s allocator',
    'XMemDestroyDecompressionContext': 'calls the title\'s allocator',
    'CrtQsortNative': 'calls the title\'s comparator: xdk_crt_qsort_tests',
    'XapiQueryPerformanceCounter': 'reads the time base: xdk_xapi_clock_tests',
    'CrtVectorConstructorIterator': 'calls the title\'s constructor: xdk_crt_vector_iterator_tests',
    'CrtVectorDestructorIterator': 'calls the title\'s destructor: xdk_crt_vector_iterator_tests',
    'XapiGetProcessHeap': 'loads a global of the title: xdk_xapi_heap_tests',
    'LuaIndex2Adr': 'reads a Lua state: xdk_lua_leaf_tests',
    'LuaHGetStr': 'reads a Lua table: xdk_lua_leaf_tests',
    'LuaTGetTm': 'reads a Lua table: xdk_lua_leaf_tests',
    'LuaBarrierF': 'calls the title\'s reallymarkobject: xdk_lua_leaf_tests',
    'LuaLinkUpvalue': 'calls the title\'s reallymarkobject: xdk_lua_leaf_tests',
    'XapiQueryPerformanceCounterOnce': 'reads the time base: xdk_xapi_clock_tests',
}
# The programs that compare natives with the function of each title tools/xdk_crt.py finds, by the kind it gives.
KIND_PROGRAMS = {'qsort': 'xdk_crt_qsort_tests_%s',
                 'QueryPerformanceCounter': 'xdk_xapi_clock_tests_%s',
                 'QueryPerformanceCounter (once)': 'xdk_xapi_clock_tests_%s'}
# The programs that compare natives with a title's own code at addresses CMakeLists.txt lists ("<title> <address> ..."),
# by the list: the program's name.
OTHER_PROGRAMS = {'XDK_MEMCPY_BUILDS': 'xdk_memcpy_builds_tests_%s', 'XDK_I3DL2_BUILDS': 'xdk_xaudio_i3dl2_builds_tests_%s',
                  'XDK_MIX_BUILDS': 'xdk_xaudio_mix_builds_tests_%s', 'XDK_XMA_BUILDS': 'xdk_xaudio_xma_builds_tests_%s_%s',
                  'XDK_EFFECT_BUILDS': 'xdk_xaudio_effect_builds_tests_%s', 'XDK_XMEM_BUILDS': 'xdk_xmem_stream_builds_tests_%s',
                  'HOST_XMEM_CONTEXT_BUILDS': 'host_xmem_context_tests_%s'}

# The handler of each function tools/crt_reference_models.py lists, by its key there.
BENCH_HANDLERS = {
    'memcpy': 'CrtMemcpy', 'copy_forward': 'CrtCopyForward', 'memmove': 'CrtMemmove', 'memset': 'CrtMemset',
    'xmemcpy': 'XMemCpy', 'xmemset': 'XMemSet', 'strlen': 'CrtStrlen', 'strcmp': 'CrtStrcmp', 'wcslen': 'CrtWcslen',
    'wcscmp': 'CrtWcscmp', 'wcscpy': 'CrtWcscpy', 'wcsncpy': 'CrtWcsncpy', 'strchr': 'CrtStrchr', 'strrchr': 'CrtStrrchr',
    'strncmp': 'CrtStrncmp', 'strncpy': 'CrtStrncpy', 'strncat': 'CrtStrncat', 'stricmp': 'CrtStricmp',
    'strstr': 'CrtStrstr', 'tolower': 'CrtTolower', 'tolower_second': 'CrtTolower', 'toupper': 'CrtToupper',
    'mbtowc': 'CrtMbtowc', 'finite': 'CrtFinite', 'isnan': 'CrtIsnan', 'sptype': 'CrtSptype', 'get_exp': 'CrtGetExp',
    'set_exp': 'CrtSetExp', 'add_exp': 'CrtAddExp', 'sin': 'CrtSin', 'cos': 'CrtCos', 'asin': 'CrtAsin',
    'atan2': 'CrtAtan2', 'pow': 'CrtPowNative', 'floor': 'CrtFloorNative', 'ceil': 'CrtCeilNative',
    'floor_fsel': 'CrtFloorNative', 'ceil_fsel': 'CrtCeilNative', 'ultod': 'CrtUint64ToDoubleNative',
    'ultod_short': 'CrtUint64ToDoubleNative', 'memcpy_s': 'CrtMemcpySNative', 'memmove_s': 'CrtMemmoveSNative',
    'wcsicmp': 'CrtWcsicmpNative', 'wcsicmp_unchecked': 'CrtWcsicmpUncheckedNative', 'atoi': 'CrtParseNative',
    'strtol': 'CrtParseNative', 'atoi64': 'CrtParseNative', 'strlen_words': 'CrtStrlenWordsNative',
    'wcschr': 'CrtWcschrNative', 'wcsstr': 'CrtWcsstrNative', 'asin_acos': 'CrtAsinAcosNative', 'exp': 'CrtExpNative',
    'get_last_error': 'XapiGetLastError', 'set_last_error': 'XapiSetLastError', 'isdigit': 'CrtCtypeNative',
}
# Two handlers whose rows share inputs: the native of the first on the code of the second is a wrong address, which the
# control must report.
CONTROL_PAIRS = [('CrtTolower', 'CrtToupper'), ('CrtStrchr', 'CrtStrrchr'), ('CrtFinite', 'CrtIsnan'),
                 ('CrtMemset', 'CrtMemmove'), ('CrtFloorNative', 'CrtCeilNative')]
# The handlers of functions that return nothing: r3 is not compared where every caller overwrites it (r3_callers).
RETURNS_NOTHING = {'PngReadFilterRow'}
# The handlers of functions whose result is in f1: r3 is not compared where tools/r3_reading.py finds no reader of the r3
# they leave in the title.
RESULT_IN_F1 = {'CrtPow', 'CrtPowNative'}
# _errno by its instructions: the thread's data + 8, or a static word without it.
ERRNO = re.compile(r'^mflr r12;stw r12,-8\(r1\);stwu r1,-96\(r1\);bl \S+;cmplwi r3,0;bne \S+;lis r11,\S+;addi r3,r11,\S+;'
                   r'b \S+;addi r3,r3,8;addi r1,r1,96;lwz r12,-8\(r1\);mtlr r12;blr\s*$')
# The most functions a callee may bring into a row's model; past it the call leaves the model (own_code::External).
CALLEE_LIMIT = 40
OUTSIDE = re.compile(r'REX_CALL_INDIRECT_FUNC|__imp__(?!sub_)|GLOBAL_LOCK|REX_QUERY_TIMEBASE|ppc_setjmp|ppc_longjmp|'
                     r'REX_MM_(?:LOAD|STORE)')
CALL = re.compile(r'\bsub_([0-9A-F]{8})\(ctx, base\)')
IF = re.compile(r'^(\s*)if \((.*)\) (goto loc_[0-9A-F]+;|return;|\{|ANY360_CPU_TRAP\(.*\);|ppc_trap\(.*\);|sub_[0-9A-F]{8}\(ctx, base\);.*)$')


class Refused(Exception):
    pass


def config(title):
    folder = ROOT / 'titles' / title
    for name in ('pipeline.json', 'progress.json'):
        if (folder / name).exists():
            return json.loads((folder / name).read_text(encoding='utf-8'))
    raise SystemExit('own_code_checks: titles/%s has no pipeline.json or progress.json' % title)


def listed(value):
    return value if isinstance(value, list) else [value] if value else []


class Image:
    """A module's image: the bytes of the guest addresses from `base`."""

    def __init__(self, path, base):
        self.path, self.base, self.size = Path(path), base, Path(path).stat().st_size

    def word(self, address):
        if not self.base <= address <= self.base + self.size - 4:
            return None
        with open(self.path, 'rb') as f:
            f.seek(address - self.base)
            return int.from_bytes(f.read(4), 'big')


def pe_base(path):
    with open(path, 'rb') as f:
        head = f.read(1024)
    at = struct.unpack_from('<I', head, 0x3C)[0] if head[:2] == b'MZ' else 0
    return struct.unpack_from('<I', head, at + 24 + 28)[0] if 0 < at < 960 else 0


def images(cfg, folders):
    """The images on this machine: the configured one (else the port's out/image/default_image.bin), and for a title of
    several modules <module>_image.bin beside it, at the base its header gives."""
    base = cfg.get('image_base', '0x82000000')
    base = int(base, 16) if isinstance(base, str) else int(base)
    main = Path(cfg.get('image') or Path(folders[0]).parent.parent / 'out' / 'image' / 'default_image.bin')
    out = [Image(main, base)] if main.is_file() else []
    if len(folders) > 1:
        for folder in folders:
            path = main.parent / (Path(folder).name + '_image.bin')
            if path.is_file() and path != main:
                out.append(Image(path, pe_base(path)))
    return out


def word(found, address):
    for image in found:
        value = image.word(address)
        if value is not None:
            return value
    return None


def hexes(*values):
    return ', '.join('0x%08Xu' % v for v in values)


def parameter_of(kind, build):
    """The bind's parameter of an automatic pick, as xdk_crt.render writes it."""
    if kind == 'ctype':
        return '{0x%08Xu, 0x%Xu}' % (build['locale'], build['mask'])
    if kind.startswith(('strtol', '_strtoi64')):
        regs = ['-1' if r is None else str(r) for r in build['registers']]
        return '{0x%08Xu, %s, %s, %uu, %uu, %uu}' % (build['locale_pointer'], 'true' if build['wide64'] else 'false',
                                                     ', '.join(regs), build['base'], build['flags'], build['save_first'])
    if kind == 'pow':
        return '{%s, 0u, %s, {%s}}' % (
            hexes(build['table'], build['zero'], build['one'], build['minus_one']),
            hexes(*(build[k] for k in ('sixteenth', 'two', 'sixteen', 'y_limit', 'huge', 'nan', 'integer_limit'))),
            hexes(*(build['log'][r] for r in xdk_crt.POW_LOG_ROLES)))
    if kind in xdk_crt.TABLES:
        return '{0x%08Xu}' % build['table']
    return ''


def handler_of(kind, build):
    if kind == 'ctype':
        return 'CrtCtypeNative'
    if kind.startswith(('strtol', '_strtoi64')):
        return 'CrtParseNative'
    if kind == 'pow':
        return 'CrtPowNative'
    if kind in xdk_crt.TABLES:
        return build.get('handler', xdk_crt.TABLES[kind][0])
    return xdk_crt.HANDLERS[kind]


def own_code_file(title):
    path = ROOT / 'titles' / title / 'own_code.json'
    return json.loads(path.read_text(encoding='utf-8')) if path.exists() else {}


def other_programs(title):
    """{address: the program that compares the title's own code there}, from the lists of layer/xdk's and
    layer/host/rexglue's CMakeLists.txt."""
    text = '\n'.join((Path(__file__).resolve().parent.parent / 'layer' / Path(folder) / 'CMakeLists.txt').read_text(
        encoding='utf-8') for folder in ('xdk', 'host/rexglue'))
    out = {}
    for name, program in OTHER_PROGRAMS.items():
        for m in re.finditer(r'^set\(%s\b([^)]*)\)' % name, text, re.M):
            for line in re.findall(r'"([^"]+)"', m.group(1)):
                fields = line.split()
                if fields[0] == title:
                    for address in re.findall(r'(?<!0x)\b[0-9A-F]{8}\b', line):
                        full = program % ((title, fields[1]) if program.count('%s') == 2 else title)
                        out.setdefault(int(address, 16), full)
    return out


def r3_callers(folder, addresses):
    """{address: how many calls to it are in the generated code, when every caller overwrites r3 before it reads it or
    branches; else 0} for functions that return nothing."""
    out = {a: 0 for a in addresses}
    bad = set()
    branch = re.compile(r'^bl? 0x([0-9a-f]{8})$')
    for _, body in xdk_crt.functions(folder):
        for i, (ins, _) in enumerate(body):
            m = branch.match(ins)
            address = int(m.group(1), 16) if m else None
            if address not in out:
                continue
            after = next((x for x, _ in body[i + 1:] if re.search(r'\br3\b', x) or x.startswith('b')), '')
            if ins.startswith('bl') and re.match(r'^(?!st|cmp|mt|dcb|tw|td)\S+ r3,', after) and len(re.findall(r'\br3\b', after)) == 1:
                out[address] += 1
            else:
                bad.add(address)
    return {a: 0 if a in bad else n for a, n in out.items()}


def closing(text, at):
    """The end of the argument list that `at` is in: the index of its closing parenthesis."""
    depth = 0
    for i in range(at, len(text)):
        if text[i] in '({[':
            depth += 1
        elif text[i] in ')}]':
            if depth == 0:
                return i
            depth -= 1
    return len(text)


def port_sources(cfg):
    out = []
    for folder in listed(cfg.get('port_src')):
        for path in sorted(Path(folder).rglob('*')):
            if path.suffix in ('.cpp', '.cc', '.h', '.hpp', '.inc') and path.is_file():
                out.append((path, xdk_crt.without_comments(path.read_text(encoding='utf-8', errors='replace'))))
    return out


def resolve(expression, sources, depth=0):
    """A bind's parameter as literals: a number, or an initializer of numbers and booleans, through the constants of the
    port's sources."""
    text = expression.strip().lstrip('&').strip()
    if re.fullmatch(r'-?(?:0x[0-9A-Fa-f]+|\d+)[uU]?|true|false|', text):
        return text
    m = re.fullmatch(r'(?:[\w:]+\s*)?\{(.*)\}', text, re.S)
    if m:
        parts, inner, start = [], m.group(1), 0
        while start < len(inner):
            depth_, i = 0, start
            while i < len(inner) and (depth_ or inner[i] != ','):
                depth_ += {'{': 1, '}': -1}.get(inner[i], 0)
                i += 1
            if inner[start:i].strip():
                parts.append(resolve(inner[start:i], sources, depth))
            start = i + 1
        return '{%s}' % ', '.join(parts)
    if depth < 4 and re.fullmatch(r'[\w:]+', text):
        name = text.split('::')[-1]
        found = set()
        for _, source in sources:
            for d in re.finditer(r'\b%s\s*(=\s*[^;{]*?(?=;|\{)|)(\{[^;]*\})?\s*;' % re.escape(name), source):
                value = (d.group(1).lstrip('= ').strip() + (d.group(2) or '')).strip()
                if value:
                    found.add(value)
        if len(found) == 1:
            return resolve(found.pop(), sources, depth + 1)
        raise Refused('parameter %s: %s in the port\'s sources' % (name, 'defined %d ways' % len(found) if found else 'not found'))
    raise Refused('parameter not read: %s' % text)


def bench_rows(title, folders):
    """(address, handler, parameter or None) of the functions the title's xdk_crt_limit_bench models."""
    if title != 'crackdown' and title not in bench.TITLE_FUNCTIONS:
        return []
    entries = {e['name']: e for e in json.loads((ROOT / 'db' / 'xdk.json').read_text(encoding='utf-8'))}
    out = []
    for key, name, *own in bench.FUNCTIONS + bench.CRACKDOWN_MORE if title == 'crackdown' else bench.TITLE_FUNCTIONS[title]:
        address = int(own[0] if own else entries[name]['titles'][title], 16)
        if key.startswith('ctype_'):
            out.append((address, 'CrtCtypeNative', '{%su, 0x%su}' % (bench.CTYPE_LOCALE[title], key[6:])))
        else:
            out.append((address, BENCH_HANDLERS[key], None))
    return out


def inventory(title, cfg, folders):
    """[(address, handler, parameter, source, name)], [(address, name, reason)], the number of other binds of the
    port. A parameter of None: to be read from the title's code (bench rows)."""
    names = {}
    path = ROOT / 'titles' / title / 'crt_names.json'
    if path.exists():
        names = {int(a, 16): v[0] for a, v in json.loads(path.read_text(encoding='utf-8')).items() if a.startswith('0x')}
    rows, refused, others, seen = [], [], 0, set()

    def add(address, handler, parameter, source, name):
        same = (address, handler, parameter and re.sub(r'\b(0x[0-9A-Fa-f]+|\d+)u\b', r'\1', parameter))
        if same not in seen and not (parameter is None and any(s[:2] == same[:2] for s in seen)):
            seen.add(same)
            rows.append((address, handler, parameter, source, names.get(address, name)))

    for folder in folders:
        for address, kind, build in xdk_crt.recognise(folder):
            handler = handler_of(kind, build)
            if handler in HANDLERS:
                add(address, handler, parameter_of(kind, build), 'automatic', kind)
            else:
                refused.append((address, kind, ELSEWHERE.get(handler, 'no inputs for %s' % handler)))
    sources = port_sources(cfg)

    def bind(address, macro, handler, parameter, source):
        state = STATE.match(handler)
        if state:
            handler = state.group(1)
        if handler in HANDLERS:
            try:
                value = resolve(parameter, sources)
                if value and HANDLERS[handler] is None:
                    raise Refused('%s takes no parameter' % handler)
                if not value and HANDLERS[handler] in ('build', 'count'):
                    raise Refused('%s bound with no parameter' % handler)
                add(address, handler, value, source, handler)
            except Refused as e:
                refused.append((address, handler, str(e)))
        else:
            refused.append((address, handler, ELSEWHERE.get(handler, 'no inputs for %s' % handler)))

    macros = {m.group(1) for _, text in sources for m in STATE_MACRO.finditer(text)}
    for _, text in sources:
        for m in BIND.finditer(text):
            line = text.rfind('\n', 0, m.start()) + 1
            if text[line:m.start()].lstrip().startswith('#'):
                continue
            arguments = text[m.end():closing(text, m.end())]
            macro = re.match(r'(\w+)\(\s*(\w+)\s*\)', arguments)
            if macro and macro.group(1) in macros:
                arguments = 'D3dState<%s>%s' % (macro.group(2), arguments[macro.end():])
            head = re.match(r'[\w:]+(?:<[^()]*?>+)?', arguments)
            handler = head.group(0) if head else ''
            address = int(m.group(2), 16)
            special = re.search(r'_BIND_(XAUDIO_\w+)$', m.group(1))
            if special:
                refused.append((address, special.group(1), ELSEWHERE.get(special.group(1), 'no inputs')))
            elif LIBRARY.match(handler) or STATE.match(handler):
                bind(address, m.group(1), handler, arguments[head.end():].strip().lstrip(',').strip(), 'bind')
            else:
                others += 1
    for address, (handler, parameter) in own_code_file(title).get('candidates', {}).items():
        bind(int(address, 16), '', handler, parameter, 'candidate')
    for address, handler, parameter in bench_rows(title, folders):
        if parameter is None and any(address == r[0] for r in rows):
            continue
        add(address, handler, parameter if parameter or HANDLERS[handler] else '', 'bench', handler)
    refused = sorted(set(refused))
    return sorted(rows, key=lambda r: (r[0], r[1], r[2] or '')), refused, others


def bodies_of(folder, wanted):
    return {a: b for a, b in xdk_crt.functions(folder) if a in wanted}


def read_parameter(handler, address, bodies):
    """A bench row's parameter from the title's code: a table, a step's address, sin's and cos's build."""
    body = bodies[address]
    if handler in ('CrtSin', 'CrtCos'):
        pair = [bench.trig_build(bodies[a], xdk_crt.table_base) for a in bodies.get('trig', [address])]
        table, one, big, saves, stores = pair[0]
        value, quadrant = next((p[4] for p in pair if p[4]), (8, 16))
        return '{%s, %uu, %uu, %s}' % (hexes(table, one, big), value, quadrant, 'true' if saves else 'false')
    if handler in ('CrtAsin', 'CrtAtan2'):
        return '{0x%08Xu}' % xdk_crt.table_base(body)
    if handler in ('XMemCpy', 'XMemSet'):
        regs, steps = {}, []
        for ins, _ in body:
            m = xdk_crt.LIS.match(ins)
            if m:
                regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
                continue
            m = re.match(r'^lwz r\d+,(-?\d+)\((r\d+)\)$', ins)
            if m and m.group(2) in regs:
                steps.append((regs[m.group(2)] + int(m.group(1))) & 0xFFFFFFFF)
        if len(set(steps)) != 1:
            raise Refused('%d step globals read in its code' % len(set(steps)))
        return '0x%08Xu' % steps[0]
    raise Refused('no parameter for %s' % handler)


def wait_form(address, body, found):
    """The GPU wait step at `address` as the test's WaitForm: the fields and words tools/xdk_d3d_wait.py reads, the
    device's words its call's result is compared with, the calls, the device's words compared with 0 and the globals."""
    form = xdk_d3d_wait.step_form(address, body)
    if not form:
        raise Refused('no GPU wait step at this address')
    device = next(m.group(2) for m in map(xdk_d3d_wait.LOAD.match, body) if m and m.group(1) == 'lwz' and m.group(3) == '0')
    text = '\n'.join(body)
    idle = re.search(r'^bl 0x([0-9a-f]{8})\nlwz (r\d+),(\d+)\(%s\)\ncmplw cr6,\2,r3\nbne cr6,\S+\nlwz (r\d+),(\d+)\(%s\)\n'
                     r'cmpwi cr6,\4,0$' % (device, device), text, re.M)
    if not idle:
        raise Refused('the words its call is compared with are not read')
    idle_call = int(idle.group(1), 16)
    after = form['calls'][form['calls'].index(idle_call) + 1:]
    zero = [int(m.group(2)) for m in re.finditer(r'^lwz (r\d+),(\d+)\(%s\)\ncmpl?wi cr6,\1,0$' % device, text, re.M)]
    regs, read, written = {}, [], []
    for ins in body:
        m = xdk_crt.LIS.match(ins)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = re.match(r'^(lwz|stw) (r\d+),(-?\d+)\((r\d+)\)$', ins)
        if m and m.group(4) in regs:
            (read if m.group(1) == 'lwz' else written).append((regs[m.group(4)] + int(m.group(3))) & 0xFFFFFFFF)
        target = re.match(r'^(?!st|cmp|b)\S+ (r\d+),', ins)
        if target:
            regs.pop(target.group(1), None)
    timeout, words = form['timeout_ms'], 0
    if timeout == 'word':
        unwritten = [a for a in read if a not in written]
        if len(unwritten) != 1:
            raise Refused('%d words may be its time-out' % len(unwritten))
        timeout, words = 0, unwritten[0]
        if not word(found, words):
            raise Refused('its time-out at 0x%08X is in no image on this machine, or 0 there' % words)
    for a in written:
        if word(found, a) is None:
            raise Refused('0x%08X, which it writes, is in no image on this machine' % a)
    if not after:
        raise Refused('no hang handler')
    return '{%s, %s, 0x%08Xu, 0x%08Xu, {%s}, {%s}}' % (
        ', '.join('%du' % v for v in (form['stop_flag'], form['stop_mask'], form['read_pointer'], int(idle.group(3)),
                                       int(idle.group(5)), form['state_read_pointer'], form['state_time'], timeout))
        + ', 0x%08Xu' % words, 'true' if form['hang_retries'] else 'false', idle_call, after[0],
        ', '.join('%du' % v for v in sorted(set(zero) - {int(idle.group(5))})),
        ', '.join('0x%08Xu' % a for a in sorted(set(written))))


def refuse_by_image(handler, parameter, found):
    """Raises when what the native reads of the image is not there: its module's image is not on this machine, or the
    word is only set while the title runs."""
    values = [int(v, 16) for v in re.findall(r'0x[0-9A-Fa-f]{8}', parameter)]
    for value in values:
        if word(found, value) is None:
            raise Refused('0x%08X is in no image on this machine' % value)
    if handler == 'CrtCtypeNative':
        table = word(found, values[0] + 200)
        if table is None or word(found, table - 1024) is None or word(found, table + 1024) is None:
            raise Refused('the class table of the locale 0x%08X is in no image on this machine' % values[0])
    if handler == 'CrtParseNative':
        info = word(found, values[0])
        table = word(found, info + 200) if info else None
        if not table or word(found, info + 172) is None or word(found, table + 512) is None:
            raise Refused('the current locale at 0x%08X is only set while the title runs' % values[0])
    if HANDLERS[handler] == 'step' and values:
        if word(found, values[0]) != {'XMemCpy': 1, 'XMemSet': 16}[handler]:
            raise Refused('the step at 0x%08X is %s in the image' % (values[0], word(found, values[0])))


def outside(address, functions, stubs):
    """Why a call to sub_<address> leaves the model, or None."""
    if address in stubs:
        return 'error report'
    if address not in functions:
        return 'not in the generated code'
    for line in functions[address].splitlines():
        if not line.strip().startswith('//') and (OUTSIDE.search(line) or ppc_model.unsupported(line)):
            return line.strip()
    return None


def closure(root, functions, stubs, memo):
    """The functions a row's model holds, callees first, and those it leaves for own_code::External."""
    why = outside(root, functions, stubs)
    if why:
        raise Refused('sub_%s: %s' % (root, why))

    def reach(address, seen):
        if address in seen or address in memo['outside']:
            return seen
        if outside(address, functions, stubs):
            memo['outside'].add(address)
            return seen
        seen.add(address)
        for callee in CALL.findall(functions[address]):
            if len(seen) > CALLEE_LIMIT:
                break
            reach(callee, seen)
        return seen

    order, external = [], set()

    def walk(address):
        if address in order or address in external:
            return
        if address != root and (address in memo['outside'] or len(reach(address, set())) > CALLEE_LIMIT
                                or address in memo['outside']):
            memo['outside'].add(address)
            external.add(address)
            return
        order.append(address)
        for callee in CALL.findall(functions[address]):
            walk(callee)

    walk(root)
    return order, external


def instrument(text, first_path, unreached):
    """The models' text with each two-way branch through own_code::Took, and the paths: (function, branch address,
    instruction, reason not taken either way)."""
    out, paths = [], []
    function, count, notes, last = None, 0, {}, ''
    digests = {}
    current = None
    for line in text.split('\n'):
        m = re.match(r'^(?:\[\[.*\]\] )?inline void sub_([0-9A-F]{8})\(Ctx& ctx, const Memory& base\) \{$', line)
        if m:
            function, count, current = int(m.group(1), 16), 0, []
            digests[function] = (len(paths), current)
        asm = xdk_crt.ASM.match(line) if function is not None else None
        if asm:
            current.append([asm.group(1), None])
            last = asm.group(1)
            count += 1
        helper = xdk_crt.HELPER.search(line) or re.search(r'\b(Save|Rest)(Gpr|Fpr|Vmx)(Lr)?\(ctx, base, (\d+)\)', line)
        if function is not None and helper and current and current[-1][1] is None and current[-1][0].startswith(('b ', 'bl ')):
            g = helper.groups()
            current[-1][1] = '__%s%s%s_%s' % (g[0].lower(), g[1].lower(), 'lr' if g[2] else '', g[3])
        label = re.match(r'^loc_([0-9A-F]{8}):', line)
        if label and int(label.group(1), 16) != function + 4 * count:
            raise Refused('sub_%08X: %s is not at instruction %d' % (function, line, count))
        if function is not None and re.match(r'^\s*switch \(', line):
            raise Refused('sub_%08X: a jump table' % function)
        branch = IF.match(line) if function is not None else None
        if branch:
            line = '%sif (::own_code::Took(%d, (%s))) %s' % (branch.group(1), first_path + len(paths), branch.group(2),
                                                              branch.group(3))
            paths.append([function, function + 4 * (count - 1), last, None, None])
        elif function is not None and re.match(r'^\s*(?:\} )?(?:else )?if \(', line):
            raise Refused('sub_%08X: a branch the counters do not know: %s' % (function, line.strip()))
        if line == '}':
            function = None
        out.append(line)
    for address, (start, body) in digests.items():
        known = unreached.get(xdk_crt.digest(xdk_crt.normalize(address, body)))
        if not known:
            continue
        for p in paths[start:]:
            if p[0] != address:
                break
            entry = known['branches'].get('+0x%X' % (p[1] - address), {})
            p[3], p[4] = entry.get('not taken'), entry.get('taken')
    return '\n'.join(out), paths


def write(path, text):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def quoted(text):
    return 'nullptr' if text is None else json.dumps(text)


def title_stubs(title):
    path = ROOT / 'titles' / title / 'crt_names.json'
    names = json.loads(path.read_text(encoding='utf-8')) if path.exists() else {}
    found = {a[2:].upper(): v[0] for a, v in names.items() if a.startswith('0x') and v[0] in bench.STUBBED | {'_invalid_parameter_noinfo'}}
    pair = bench.TITLE_STUBS.get(title)
    if pair:
        found.update({pair[0]: '_errno', pair[1]: '_invalid_parameter'})
    return found


def called_from(functions, roots):
    """The roots and what they call directly, in the generated code."""
    out = [r for r in roots if r in functions]
    return out + sorted({c for r in out for c in CALL.findall(functions[r]) if c in functions} - set(out))


def instructions(text):
    return [m.group(1).strip() for m in map(xdk_crt.ASM.match, text.split('\n')) if m]


def find_stubs(functions, roots, stubs):
    """The _errno and _invalid_parameter the functions at `roots` call, by their instructions: _errno is ERRNO, the
    other is called with five zeros after it."""
    out = dict(stubs)
    for root in roots:
        text = functions.get(root, '')
        for callee in set(CALL.findall(text)) - set(out):
            if callee in functions and ERRNO.match(';'.join(instructions(functions[callee]))):
                out[callee] = '_errno'
        zeros, after = set(), False
        for ins in instructions(text):
            m = re.match(r'^bl 0x([0-9a-f]{8})$', ins)
            if m:
                callee = m.group(1).upper()
                if after and zeros >= {3, 4, 5, 6, 7} and callee not in out:
                    out[callee] = '_invalid_parameter'
                after, zeros = out.get(callee) == '_errno', set()
            m = re.match(r'^li r([3-7]),0$', ins)
            if m:
                zeros.add(int(m.group(1)))
    return out


def write_models(out, folders, stubs, rows, title):
    """The models of the rows' functions, one header a generated folder; {row index: ...} and the paths."""
    unreached = json.loads(UNREACHED.read_text(encoding='utf-8')) if UNREACHED.exists() else {}
    paths, headers, done, refused = [], [], {}, {}
    # The GPU wait steps have models of their own: each call of theirs is the test's to answer.
    for n, folder, alone in [(n, f, a) for n, f in enumerate(folders) for a in (False, True)]:
        if alone and not any(r[1] == 'D3dGpuWaitStep' for r in rows):
            continue
        functions = ppc_model.functions(folder)
        stubs.update(find_stubs(functions, called_from(functions, ['%08X' % r[0] for r in rows]), stubs))
        memo = {'outside': set()}
        roots = {}
        for i, row in enumerate(rows):
            root = '%08X' % row[0]
            if i in done or root not in functions or alone != (row[1] == 'D3dGpuWaitStep'):
                continue
            if alone:
                roots[i] = (root, ([root], set(CALL.findall(functions[root]))))
                continue
            try:
                roots[i] = (root, closure(root, functions, stubs, memo))
                refused.pop(i, None)
            except Refused as e:
                refused[i] = str(e)
        if not roots:
            continue
        space = '%s_%d' % ('wait' if alone else 'own', n)
        header = out / ('own_code_%s.h' % space)
        externals = set().union(*(e for _, (_, e) in roots.values()))
        argv = []
        for e in sorted(externals):
            argv += ['--external', e]
        while True:
            saved, sys.argv = sys.argv, ['ppc_model.py', *argv, folder, space, str(header),
                                         *sorted({r for r, _ in roots.values()})]
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    ppc_model.main()
            finally:
                sys.argv = saved
            text = header.read_text(encoding='utf-8')
            try:
                text, more = instrument(text, len(paths), unreached)
                break
            except Refused as e:
                bad = re.match(r'sub_([0-9A-F]{8})', str(e)).group(1)
                for i in [i for i, (_, (order, _)) in roots.items() if bad in order]:
                    refused[i] = str(e)
                    del roots[i]
                if not roots:
                    header.unlink()
                    break
        if not roots:
            continue
        write(header, text)
        headers.append((header.name, text.count('\n')))
        own = {r for r, _ in roots.values()}
        first = len(paths)
        paths += more
        by_function = {}
        for k, p in enumerate(more):
            by_function.setdefault('%08X' % p[0], []).append(first + k)
        for i, (root, (order, external)) in roots.items():
            mine, queue = [], [root]
            while queue:
                f = queue.pop(0)
                if f in mine:
                    continue
                mine.append(f)
                queue += [c for c in CALL.findall(functions[f]) if c in order and c not in own]
            done[i] = {'model': 'any360::xdk::reference::%s::sub_%s' % (space, root),
                       'functions': mine, 'externals': sorted(external),
                       'paths': sorted(k for f in mine for k in by_function.get(f, []))}
    for i, row in enumerate(rows):
        if i not in done and i not in refused:
            refused[i] = 'not in the generated code'
    return headers, done, refused, paths


def build(title, out):
    cfg = config(title)
    folders = [f for f in listed(cfg.get('generated')) if Path(f).is_dir()]
    if not folders:
        print('own_code_checks: %s: no generated code on this machine' % title)
        return None
    found = images(cfg, folders)
    rows, refused, others = inventory(title, cfg, folders)
    rows = [(a, h, None if h == 'D3dGpuWaitStep' else p, s, n) for a, h, p, s, n in rows]
    pending = {r[0] for r in rows if r[2] is None}
    bodies = {}
    for folder in folders:
        if pending:
            bodies.update(bodies_of(folder, pending))
    bodies['trig'] = [r[0] for r in rows if r[1] in ('CrtSin', 'CrtCos') and r[0] in bodies]
    kept = []
    for address, handler, parameter, source, name in rows:
        try:
            if parameter is None:
                if address not in bodies:
                    raise Refused('not in the generated code')
                if handler == 'D3dGpuWaitStep':
                    kept.append((address, handler, wait_form(address, [i for i, _ in bodies[address]], found), source, name))
                    continue
                try:
                    parameter = read_parameter(handler, address, bodies)
                except (SystemExit, xdk_crt.Unrecognised) as e:
                    raise Refused(str(e))
            if HANDLERS[handler] in ('build', 'step'):
                refuse_by_image(handler, parameter, found)
            kept.append((address, handler, parameter, source, name))
        except Refused as e:
            refused.append((address, name, str(e)))
    stubs = title_stubs(title)
    headers, models, unmodelled, paths = write_models(out, folders, stubs, kept, title)
    refused += [(kept[i][0], kept[i][4], why) for i, why in unmodelled.items()]
    proven = [(kept[i], models[i]) for i in sorted(models)]
    void = {r[0] for r, _ in proven if r[1] in RETURNS_NOTHING}
    callers = {}
    for folder in folders if void else []:
        for address, n in r3_callers(folder, void).items():
            callers[address] = callers.get(address, 0) + n
    unread = {a: 'void, %d callers overwrite it' % n for a, n in callers.items() if n}
    kept_r3 = []
    elsewhere_result = {r[0] for r, _ in proven if r[1] in RESULT_IN_F1}
    hand = {int(a, 16) for a in own_code_file(title).get('r3_left', {})}
    for folder in folders if elsewhere_result else []:
        for address, (sentence, stops) in r3_reading.reading(folder, elsewhere_result, hand).items():
            if stops:
                kept_r3.append('r3 compared: %08X %s' % (address, '; '.join(stops)))
            else:
                unread[address] = sentence
    programs = {a: KIND_PROGRAMS[n] % title for a, n, _ in refused if n in KIND_PROGRAMS}
    programs.update(other_programs(title))
    elsewhere = sorted({a: (a, n, programs[a]) for a, n, _ in refused if a in programs}.values())
    refused = sorted({r for r in refused if r[0] not in programs})
    write_rows(out, title, found, proven, elsewhere, refused, others, headers, paths, unread, stubs)
    lines = ['%s: %d rows, %d addresses in another program, %d not proven, %d other binds of the port (not of these '
             'libraries)' % (title, len(proven), len(elsewhere), len(refused), others)]
    lines += ['row %08X %s (%s, %s%s): %d functions, %d branches%s'
              % (r[0], r[4], r[1], r[3], ', ' + r[2] if r[2] else '', len(m['functions']), len(m['paths']),
                 ', leaves the model at ' + ' '.join(m['externals']) if m['externals'] else '') for r, m in proven]
    lines += ['r3 not compared: %08X %s' % u for u in sorted(unread.items())] + kept_r3
    lines += ['in %s: %08X %s' % (program, a, n) for a, n, program in elsewhere]
    lines += ['not proven: %08X %s %s' % r for r in refused]
    lines.append('models: %s' % ', '.join('%s %d lines' % h for h in headers))
    write(out / 'own_code.txt', '\n'.join(lines) + '\n')
    return lines


def write_rows(out, title, found, proven, elsewhere, refused, others, headers, paths, unread, stubs):
    models = ['// Generated by tools/own_code_checks.py: %s\'s recompiled functions, their branches counted.' % title,
              '#pragma once', ''] + ['#include "%s"' % name for name, _ in headers]
    write(out / 'own_code_models.h', '\n'.join(models) + '\n')
    errno = sorted(a for a, n in stubs.items() if n == '_errno')
    reports = sorted(a for a, n in stubs.items() if n != '_errno')
    text = ['// Generated by tools/own_code_checks.py: the rows of %s\'s own-code check.' % title, '#pragma once', '',
            'namespace own_code {', 'inline const char* const kTitle = "%s";' % title,
            'inline const std::vector<uint32_t> kErrnoFunctions = {%s};' % ', '.join('0x%su' % a for a in errno),
            'inline const std::vector<uint32_t> kReportFunctions = {%s};' % ', '.join('0x%su' % a for a in reports),
            'inline constexpr uint32_t kOtherBinds = %du;' % others,
            'inline const std::vector<ImageFile> kImages = {%s};'
            % ', '.join('{%s, 0x%08Xu}' % (json.dumps(i.path.as_posix()), i.base) for i in found),
            'inline const std::vector<Path> kPaths = {']
    text += ['    {0x%08Xu, 0x%08Xu, %s, {%s, %s}},' % (p[0], p[1], json.dumps(p[2]), quoted(p[3]), quoted(p[4])) for p in paths]
    text += ['};', 'inline const std::vector<NotProven> kElsewhere = {']
    text += ['    {0x%08Xu, %s, %s},' % (a, json.dumps(n), json.dumps(program)) for a, n, program in elsewhere]
    text += ['};', 'inline const std::vector<NotProven> kNotProven = {']
    text += ['    {0x%08Xu, %s, %s},' % (a, json.dumps(n), json.dumps(w)) for a, n, w in refused]
    text += ['};', 'inline void AddRows(std::vector<Row>& rows) {']
    for (address, handler, parameter, source, name), m in proven:
        text.append('  rows.push_back(%s({0x%08Xu, %s, %s, &%s, {%s}%s}%s));'
                    % (handler, address, json.dumps(name), json.dumps('%s, %s' % (handler, source)), m['model'],
                       ', '.join(str(p) for p in m['paths']), ', ' + json.dumps(unread[address]) if address in unread else '',
                       ', ' + parameter if parameter else ''))
    text += ['}', '// The native of one address on the code of another: each must be reported different.',
             'inline void AddWrongAddresses(std::vector<Row>& rows) {']
    text += ['  ' + line for line in wrong_addresses(proven)]
    text += ['}', '}  // namespace own_code']
    write(out / 'own_code_rows.h', '\n'.join(text) + '\n')


def wrong_addresses(proven):
    by_handler = {}
    for row, m in proven:
        by_handler.setdefault(row[1], []).append((row, m))
    out = []

    def pair(a, b):
        (ra, _), (rb, mb) = a, b
        name = '%s of %08X on the code of %08X' % (ra[4], ra[0], rb[0])
        out.append('rows.push_back(%s({0x%08Xu, %s, %s, &%s, {}}%s));'
                   % (ra[1], rb[0], json.dumps(name), json.dumps(ra[1] + ', wrong address'), mb['model'],
                      ', ' + ra[2] if ra[2] else ''))

    for left, right in CONTROL_PAIRS:
        if left in by_handler and right in by_handler:
            pair(by_handler[left][0], by_handler[right][0])
    for (address, handler, form, _, name), m in by_handler.get('D3dGpuWaitStep', [])[:1]:
        out.append('rows.push_back(%s({0x%08Xu, "%s with a sleep after a 0", "%s, wrong binding", &%s, {}}, %s, true));'
                   % (handler, address, name, handler, m['model'], form))
    ctypes = by_handler.get('CrtCtypeNative', [])
    other = next((c for c in ctypes[1:] if c[0][2] != ctypes[0][0][2]), None)
    if other:
        pair(ctypes[0], other)
    return out


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    title = sys.argv[1]
    if sys.argv[2] == '--list':
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            lines = build(title, Path(folder))
        print('\n'.join(lines or []))
        return
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    lines = build(title, out)
    if lines is None:
        raise SystemExit(1)
    print(lines[0])
    print(lines[-1])


if __name__ == '__main__':
    main()
