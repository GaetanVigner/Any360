#!/usr/bin/env python3
"""Builds the Any360 database: every function of the Xbox 360 platform surface a native port has to provide, whatever
the title, with its state and the known titles that use it. Three tables, written to db/:

  db/system_calls.json  every export of xboxkrnl.exe, xam.xex and xbdm.dll the reference runtime knows (name, library,
                        ordinal, kind, group), the reference's state (implemented / stub / missing in ReXGlue), the
                        Any360 state (native in this repository, ported in a title's repository, todo) and the titles
                        importing it, and looked_up, the titles that resolve it by ordinal at run time (db/system_lookups.json)
  db/instructions.json  every PowerPC / VMX128 instruction id of the recompiler's table, its family, whether the
                        reference recompiler handles it, the titles that execute it, and what the id is on the console
                        (`xenon`, tools/xenon_isa.py): instruction, form (of another id: the same words), other (another
                        processor's: the Xenon reads the word as another id, or it is illegal) or unknown
  db/xdk.json           the statically linked XDK library functions known by name (D3D, CRT, XAudio...), with the
                        address each title has them at; grows with signature matching
  db/gpu.json           every GPU unit (PM4 opcode, shader opcode, primitive type, format, render feature) with its
                        state: native in layer/gfx and tested, handled by the reference GPU, or missing (tools/gpu_units.py)
  db/summary.json       the counts the progress page and README quote

Inputs: the SDK of the first title whose pipeline.json names one (tools/coverage.py reads its tables), the per-title
coverage reports docs/coverage/<title>.json, each title's port sources (for the imports it already provides natively),
db/xdk_seed.json (hand-kept names), db/xmsg_seed.json (the XMsg messages, units of their own), layer/sys/ppc/*.cpp (the system calls the layer provides) and layer/sys/native.json. Standard library only.

  python tools/build_db.py
"""
import json
import re
import sys
from collections import Counter
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import coverage  # noqa: E402  (tools/coverage.py: the SDK readers and the instruction families)
import cpu_tested  # noqa: E402
import xenon_isa  # noqa: E402
import gpu_units  # noqa: E402  (tools/gpu_units.py: the GPU units and their states)
import inventory  # noqa: E402  (tools/inventory.py: a title's generated folders)
import system_call_proofs  # noqa: E402

DB = ROOT / 'db'
TITLES = ROOT / 'titles'
COVERAGE = ROOT / 'docs' / 'coverage'
NATIVE = ROOT / 'layer' / 'sys' / 'native.json'
UNKNOWN = ROOT / 'layer' / 'sys' / 'include' / 'any360' / 'sys' / 'unknown_calls.inc'

# Group of an export the reference does not implement, from its name (the implemented ones take the group of the
# source file that implements them, Xenia's grouping).
KERNEL_GROUPS = [
    ('XMA', 'audio xma'), ('XAudio', 'audio'), ('XeCrypt', 'crypt'), ('XeKeys', 'crypt'), ('Dbg', 'debug'),
    ('Rtl', 'rtl'), ('Mm', 'memory'), ('Ob', 'ob'), ('Io', 'io'), ('Nt', 'io'), ('Fsc', 'io'), ('Vd', 'video'),
    ('Hal', 'hal'), ('Ke', 'threading'), ('Kf', 'threading'), ('Ex', 'misc'), ('Xex', 'module'), ('Hid', 'hid'),
    ('Str', 'strings'), ('Usbcam', 'usbcam'), ('XUsb', 'usbcam'), ('Xe', 'misc'), ('Kd', 'debug'), ('Ps', 'threading'),
    ('Int', 'misc'), ('Ipc', 'misc'), ('Sata', 'io'), ('Smc', 'hal'), ('Stf', 'io'), ('Xpa', 'misc'), ('Vsnprintf', 'strings'),
    ('Nls', 'strings'), ('Kis', 'misc'), ('Mcr', 'misc'), ('Oda', 'misc'), ('Pfp', 'misc'), ('Usbd', 'usb'), ('Mtpd', 'usb'),
    ('XInputd', 'hid'), ('XVoiced', 'hid'), ('Drv', 'hid'), ('Etx', 'net'), ('Nic', 'net'), ('Wifi', 'net'), ('Iptv', 'net'),
    ('Dump', 'debug'), ('Ki', 'debug'), ('Ani', 'video'), ('LDI', 'misc'), ('_', 'strings'), ('Xbox', 'info'),
    ('Mic', 'devices'), ('Svod', 'devices'), ('Rmc', 'devices'), ('Nomnil', 'devices'), ('Mca', 'devices'), ('Detroit', 'devices'),
    ('DevAuth', 'devices'), ('NullCable', 'devices'), ('Ema', 'devices'), ('Tid', 'devices'), ('Dm', 'debug'), ('Title', 'devices'),
    ('Vgc', 'devices'), ('Vvc', 'devices'), ('Ve', 'devices'), ('Rgc', 'misc'),
]
WIN32 = ('Get', 'Set', 'Create', 'Wait', 'Sleep', 'Release', 'Reset', 'Open', 'Duplicate', 'Exit', 'Resume', 'Raise', 'Cancel',
         'System', 'Is', 'Query', 'Local', 'File', 'Debug', 'Close', 'Enter', 'Leave', 'Initialize', 'Delete', 'Try', 'Terminate',
         'Suspend', 'Interlocked', 'Virtual', 'Heap', 'Output', 'Tls', 'Load', 'Free', 'Find', 'Read', 'Write', 'Flush', 'Move',
         'Remove', 'Copy', 'Compare', 'Char', 'lstr', 'wsprintf', 'MultiByte', 'WideChar', 'Format')
XAM_GROUPS = [
    ('NetDll_', 'net'), ('XNet', 'net'), ('XHttp', 'net'), ('XRnm', 'net'), ('XStorage', 'net'), ('XamUser', 'user'),
    ('XUser', 'user'), ('XamContent', 'content'), ('XContent', 'content'), ('XamShow', 'ui'), ('Xui', 'ui'), ('XamInput', 'input'),
    ('XInput', 'input'), ('XamVoice', 'voice'), ('XamNotify', 'notify'), ('XNotify', 'notify'), ('XamEnum', 'enum'),
    ('XamLoader', 'module'), ('XamAvatar', 'avatar'), ('XamParty', 'party'), ('XamTask', 'task'), ('XamVideo', 'video'),
    ('XamNui', 'nui'), ('XamSession', 'live'), ('XSession', 'live'), ('XLive', 'live'), ('XOnline', 'live'), ('XLocator', 'live'),
    ('XMsg', 'msg'), ('XGetLanguage', 'locale'), ('XGetLocale', 'locale'), ('XamGetLocale', 'locale'), ('XGetAVPack', 'video'),
    ('XGetVideo', 'video'), ('XMP', 'media'), ('XMedia', 'media'), ('XAudio', 'audio'), ('XMA', 'audio'), ('XString', 'strings'),
    ('XamTitle', 'info'), ('XamGet', 'info'), ('XamCache', 'misc'), ('XamAlloc', 'misc'), ('XamFree', 'misc'),
    ('XamProfile', 'user'), ('XamUpdate', 'module'), ('XamPackage', 'content'), ('XamIpty', 'ui'), ('XamShutdown', 'misc'),
    ('XamFirst', 'misc'), ('XamInput', 'input'), ('XFriends', 'live'), ('XPresence', 'live'), ('XMarketplace', 'live'),
    ('XamMarketplace', 'live'), ('XamPii', 'user'), ('XamAccount', 'user'), ('XamDevice', 'content device'), ('XamVoiceChat', 'voice'),
    ('XamXnet', 'net'), ('XamPlayTimer', 'misc'), ('XamUsb', 'misc'), ('XamSwap', 'misc'), ('XamBuild', 'misc'), ('XamNavigate', 'ui'),
    ('XamShowPartyUI', 'party'), ('XamReadTile', 'content'), ('XamWriteTile', 'content'), ('XamSetDashContext', 'ui'),
    ('XamGetDashContext', 'ui'), ('XamSetDvdLaunch', 'module'), ('XamIs', 'info'), ('XamFeature', 'info'),
    ('XamLive', 'live'), ('XamVerify', 'crypt'), ('XamApp', 'module'), ('XamSetNuiLaunch', 'nui'), ('XamMute', 'voice'),
    ('XamHud', 'ui'), ('XamSys', 'misc'), ('Rtl', 'rtl'), ('D3D', 'graphics'), ('Controlpack', 'input'), ('g_', 'ui'), ('Curl', 'net'), ('PIX', 'debug'), ('XamBackground', 'background download'), ('XamNetwork', 'net'),
    ('XamFitness', 'fitness'), ('XamPlay', 'media'), ('XamLrc', 'media'), ('XamOffline', 'live'), ('Xamp', 'media'),
    ('XCustom', 'ui'), ('XamWeb', 'net'), ('RtlDebug', 'debug'), ('XamReminder', 'ui'), ('XMem', 'memory'),
    ('XamXlfs', 'file'), ('XGet', 'info'), ('XAutomation', 'debug'), ('EnumerateMedia', 'media'), ('ControlPack', 'input'),
    ('XamMedia', 'media'), ('Upnp', 'net'), ('GamerCard', 'user'), ('XamCert', 'crypt'), ('XOnline', 'live'), ('XG', 'graphics'),
    ('XamInstrumentation', 'debug'), ('XDebug', 'debug'), ('XamFamily', 'user'), ('XamDebug', 'debug'), ('XamDownload', 'content'),
    ('XamPng', 'ui'), ('Xnp', 'net'), ('XamRead', 'content'), ('XamWrite', 'content'), ('XamGet', 'info'), ('XamSet', 'info'),
    ('XamIs', 'info'), ('XamDbg', 'debug'), ('XamDev', 'content device'), ('XamEnable', 'misc'), ('XamCode', 'misc'), ('XamUserGet', 'user'), ('XamUserWrite', 'user'), ('XamUserRead', 'user'),
    ('XamUserCreate', 'user'), ('XamUserIs', 'user'), ('Xam', 'misc'), ('X', 'misc'),
]


def load_json(path, default=None):
    return json.loads(path.read_text(encoding='utf-8')) if path.exists() else default


def titles():
    """Known titles: those with a pipeline (their recomp's generated code), and those known only by their import list
    (titles/<title>/imports.json, read from a port's own kernel)."""
    out = {}
    for cfg_path in sorted(TITLES.glob('*/pipeline.json')):
        cfg = load_json(cfg_path)
        out[cfg_path.parent.name] = {'config': cfg, 'coverage': load_json(COVERAGE / f'{cfg_path.parent.name}.json', {}),
                                     'inventory': load_json(COVERAGE / f'inventory-{cfg_path.parent.name}.json', {})}
    for list_path in sorted(TITLES.glob('*/imports.json')):
        name = list_path.parent.name
        if name in out:
            continue
        listed = load_json(list_path)
        out[name] = {'config': {'source': listed.get('source', ''), 'description': listed.get('title', '')},
                     'coverage': {'imports': [{'name': n, 'port': state} for n, state in listed['imports'].items()]},
                     'inventory': {}}
    return out


# Calls a native port needs from the graphics and audio layers rather than from any360::sys; the MVP counts the rest.
GFX_AUDIO_CALLS = {'VdInitializeEngines', 'VdShutdownEngines', 'VdInitializeRingBuffer', 'VdEnableRingBufferRPtrWriteBack',
                   'VdSetGraphicsInterruptCallback', 'VdSwap', 'VdPersistDisplay', 'VdSetSystemCommandBuffer',
                   'VdQuerySystemCommandBuffer', 'VdGetSystemCommandBuffer', 'VdSetSystemCommandBufferGpuIdentifierAddress',
                   'VdCallGraphicsNotificationRoutines', 'VdInitializeScalerCommandBuffer', 'VdRetrainEDRAM', 'VdRetrainEDRAMWorker',
                   'VdIsHSIOTrainingSucceeded', 'VdEnableDisableClockGating'}


def is_gfx_audio(row):
    return row['name'] in GFX_AUDIO_CALLS or row['group'] in ('audio', 'audio xma')


def call_sites(known):
    """title -> {import: number of call sites in the recompiled code} for titles whose generated code is at hand."""
    sites = {}
    for t, k in known.items():
        folders = [d for d in inventory.generated_dirs(k['config'].get('generated')) if d.exists()]
        if not folders:
            continue
        counter = Counter()
        for path in inventory.generated_files(folders, '*_recomp.*.cpp'):
            counter.update(re.findall(r'__imp__([A-Za-z0-9_]+)\(ctx', coverage.read(path)))
        sites[t] = counter
    return sites


def group_of(name, library, implemented_file):
    if library == 'xbdm':
        return 'debug monitor'
    if implemented_file:
        stem = implemented_file.stem
        for prefix in (library + '_', 'xboxkrnl_', 'xam_', 'xbdm_'):
            if stem.startswith(prefix):
                stem = stem[len(prefix):]
        return stem.replace('_', ' ')
    if library == 'xbdm':
        return 'debug monitor'
    for prefix, group in (KERNEL_GROUPS if library == 'xboxkrnl' else XAM_GROUPS):
        if name.startswith(prefix):
            return group
    if library == 'xam' and name.startswith(WIN32):
        return 'win32'
    return 'other'


def sdk_export_files(sdk):
    """name -> the kernel source file that implements (or stubs) it."""
    kernel = sdk / 'src' / 'kernel'
    files = {}
    for path in kernel.rglob('*.cpp'):
        for _macro, _raw, name in coverage.EXPORT.findall(coverage.read(path)):
            files.setdefault(name, path)
    return files


def port_imports(port_src):
    """The imports a title's port provides itself (REX_HOOK_RAW(__imp__X) or any other use of the import symbol)."""
    names = set()
    if not port_src or not port_src.exists():
        return names
    for path in port_src.rglob('*'):
        if path.suffix in ('.cpp', '.h', '.inc', '.hpp'):
            names |= set(re.findall(r'__imp__([A-Za-z0-9_]+)', coverage.read(path)))
    return names


def message_rows(known):
    """The XMsg messages of db/xmsg_seed.json as units of their own: kind message, ordinal the message id, the titles
    and call sites of the known titles that send them."""
    rows = []
    for m in load_json(DB / 'xmsg_seed.json', {'messages': []})['messages']:
        titles_using = sorted(t for t in m['titles'] if t in known)
        rows.append({'name': m['name'], 'library': 'xam', 'ordinal': int(m['id'], 16), 'kind': 'message',
                     'group': 'messages', 'reference': m['reference'], 'any360': m.get('any360', 'todo'),
                     'titles': titles_using, 'message_sites': {t: n for t, n in m['sites'].items() if t in known},
                     'note': m['note']})
    return rows


def build_system_calls(sdk, known, native):
    exports = coverage.sdk_exports(sdk)
    files = sdk_export_files(sdk)
    used = {t: {i['name'] for i in k['coverage'].get('imports', [])} for t, k in known.items()}
    ported = {t: port_imports(Path(k['config']['port_src'])) & used[t] if k['config'].get('port_src') else set() for t, k in known.items()}
    stub = native.get('stub', {})
    notes = native.get('notes', {})  # what a native call's behaviour rests on
    proofs = system_call_proofs.load()
    lookups = load_json(DB / 'system_lookups.json', {})  # exports a title looks up by ordinal, which its imports miss
    rows = []
    for name, e in exports.items():
        if e['ordinal'] is None and name.startswith(XDK_PREFIXES):
            continue  # a statically linked library function the reference hooks by name: db/xdk.json
        titles_using = sorted(t for t in known if name in used[t])
        state = 'stub' if name in stub else 'native' if name in native.get('system_calls', []) else \
            'ported' if any(name in ported[t] for t in titles_using) else 'todo'
        row = {'name': name, 'library': e['library'], 'ordinal': e['ordinal'], 'kind': e['kind'],
               'group': group_of(name, e['library'], files.get(name) if e['state'] in ('implemented', 'variable') else None),
               'reference': 'implemented' if e['state'] in ('implemented', 'variable') else e['state'],
               'any360': state, 'titles': titles_using}
        looked_up = sorted(t for t in lookups.get(e['library'], {}).get(str(e['ordinal']), []) if t in known)
        if looked_up:
            row['looked_up'] = looked_up
        if name in stub:
            row['note'] = stub[name]
        elif name in notes:
            row['note'] = notes[name]
        if state == 'native':
            row['proof'] = system_call_proofs.proof(proofs.get(name))
            if row['proof'] == 'uncertain':  # answered, its contract a guess: not counted as native
                row['any360'] = 'uncertain'
                row['note'] = proofs[name]['unknown']
        rows.append(row)
    # Imports of a known title the reference does not know at all.
    for t in known:
        for name in used[t] - set(exports):
            row = next((r for r in rows if r['name'] == name), None)
            if row:
                row['titles'].append(t)
            else:
                library = 'xam' if name.startswith('X') else 'xboxkrnl'
                rows.append({'name': name, 'library': library, 'ordinal': None, 'kind': 'function',
                             'group': group_of(name, library, None), 'reference': 'missing',
                             'any360': 'ported' if name in ported[t] else 'todo', 'titles': [t]})
    rows.extend(message_rows(known))
    rows.sort(key=lambda r: (r['library'], r['ordinal'] if r['ordinal'] is not None else 1 << 30, r['name']))
    return rows


def build_instructions(sdk, known, native):
    ids, dispatch = coverage.sdk_instructions(sdk)
    mnemonics = {}
    for mnemonic, ident in ids.items():
        mnemonics.setdefault(ident, mnemonic)
    counts = {t: Counter() for t in known}
    for t, k in known.items():
        for item in k['coverage'].get('instructions', []):
            counts[t][item['id']] += item['count']
    states, bound = cpu_tested.states(sdk), native.get('instructions', [])
    aliases = cpu_tested.flow_times(sdk)[1]
    answers = xenon_isa.load(sdk, {ident for c in counts.values() for ident in c})
    rows = []
    for ident, mnemonic in sorted(mnemonics.items()):
        rows.append({'id': ident, 'mnemonic': mnemonic, 'family': coverage.family(mnemonic),
                     'reference': 'handled' if ident in dispatch else 'missing',
                     'any360': 'native' if ident in bound else states[ident] if ident in states else
                               'not_xenon' if answers[ident]['answer'] == 'other' else 'todo',
                     'xenon': answers[ident]['answer'],
                     **{k: mnemonics[answers[ident][k]] for k in ('of', 'reads', 'invalid_form_of') if k in answers[ident]},
                     **({'timed_as': aliases[ident]} if ident in aliases else {}),
                     'titles': {t: counts[t][ident] for t in known if counts[t][ident]}})
    return rows


XDK_PREFIXES = ('D3D', 'XG', 'XMA', 'XAudio', 'XACT', 'Xui')


def xdk_library(name):
    return 'XAudio' if name.startswith(('XMA', 'XAudio')) else 'XACT' if name.startswith('XACT') else         'XGraphics' if name.startswith('XG') else 'XUI' if name.startswith('Xui') else 'D3D'


NATIVES_H = ROOT / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' / 'host' / 'xdk_natives.h'
D3D_STATE_H = ROOT / 'layer' / 'xdk' / 'include' / 'any360' / 'xdk' / 'd3d_state.h'
PERF_FUNCTIONS = ROOT / 'docs' / 'perf' / 'functions.json'


def _title_code_of(natives_text, struct):
    """The kTitleCode expression of a binding kind of xdk_natives.h (struct <name> {...}), '' when it has none."""
    m = re.search(r'\bstruct ' + struct + r'\s*\{(.*?)\n\};', natives_text, re.S)
    if not m:
        raise ValueError(f'xdk_natives.h: no struct {struct}')
    t = re.search(r'static constexpr bool kTitleCode\s*=\s*([^;]+);', m.group(1))
    return t.group(1).strip() if t else ''


def title_code_getters(natives_text=None, state_text=None):
    """{Crackdown address: bench row name} of the D3D getters whose binding runs the title's own code: kTitleCode of
    xdk_natives.h's Field (F.Reads(): the fields of d3d_state.h whose op reads) and GetRenderState (every
    D3dRenderStateRead)."""
    natives_text = natives_text if natives_text is not None else NATIVES_H.read_text(encoding='utf-8')
    state_text = state_text if state_text is not None else D3D_STATE_H.read_text(encoding='utf-8')
    out = {}
    field = _title_code_of(natives_text, 'Field')
    if field not in ('', 'false', 'true', 'F.Reads()'):
        raise ValueError(f'xdk_natives.h Field: kTitleCode = {field}, which build_db.py cannot read')
    if field in ('true', 'F.Reads()'):
        ops = re.search(r'enum class Op : \w+ \{([^}]*)\}', state_text)
        first = re.search(r'bool Reads\(\) const \{ return op >= Op::(k\w+); \}', state_text)
        if not ops or not first:
            raise ValueError('d3d_state.h: D3dField::Op or Reads() not found')
        order = [o.strip() for o in ops.group(1).split(',')]
        reading = set(order[order.index(first.group(1)):])
        makers = {name: op for name, op in re.findall(
            r'constexpr D3dField (\w+)\([^)]*\) \{\s*(?:const [^;]+;\s*)?return \{D3dField::Op::(k\w+)', state_text)}
        for kind, maker, comment, address in re.findall(
                r'inline constexpr D3dField (k\w+) = (\w+)\(.*?//\s*(\S+) \(sub_([0-9A-F]{8})\)', state_text):
            if maker not in makers:
                raise ValueError(f'd3d_state.h: {kind} made by {maker}, whose op build_db.py cannot read')
            if field == 'true' or makers[maker] in reading:
                out[int(address, 16)] = 'Field_' + comment
    render = _title_code_of(natives_text, 'GetRenderState')
    if render not in ('', 'false', 'true'):
        raise ValueError(f'xdk_natives.h GetRenderState: kTitleCode = {render}, which build_db.py cannot read')
    if render == 'true':
        m = re.search(r'((?://[^\n]*\n)+)enum class D3dRenderStateRead : \w+ \{([^}]*)\}', state_text)
        if not m:
            raise ValueError('d3d_state.h: D3dRenderStateRead not found')
        addresses = re.findall(r'sub_([0-9A-F]{8})', m.group(1))
        members = [x.strip()[1:] for x in m.group(2).split(',') if x.strip()]
        if len(addresses) != len(members):
            raise ValueError('d3d_state.h: D3dRenderStateRead\'s comment names an address for each member, in order')
        out.update({int(a, 16): 'GetRenderState_' + s for a, s in zip(addresses, members)})
    return out


def mark_title_code(rows, getters, perf):
    """The rows of the getters of title_code_getters: any360 'title_code' (a native written, the title's code run), with
    their measure (docs/perf/functions.json, "not bound") in 'measured' and the note. Raises when code, database and
    measures disagree."""
    by_address = {}
    for r in rows:
        if 'crackdown' in r['titles']:
            by_address[int(r['titles']['crackdown'], 16)] = r
    measures = {p['function']: p for p in perf if (p.get('versus') or '').endswith('not bound')}
    for address, bench in sorted(getters.items()):
        r = by_address.get(address)
        if r is None:
            raise ValueError(f'kTitleCode getter sub_{address:08X} ({bench}) has no row in db/xdk.json (titles.crackdown)')
        if r['any360'] != 'native':
            raise ValueError(f'kTitleCode getter {r["name"]} is {r["any360"]}, not native (layer/sys/native.json "xdk")')
        p = measures.get(bench)
        if p is None:
            raise ValueError(f'kTitleCode getter {r["name"]}: no "not bound" measure {bench} in docs/perf/functions.json')
        r['any360'] = 'title_code'
        r['measured'] = {'ns': p['ns'], 'title_ns': p['versus_ns'], 'archive': p['archive']}
        r['note'] = (f"native written and tested, the title's code kept on purpose (kTitleCode, any360/host/xdk_natives.h): "
                     f"ours {p['ns']:.2f} ns a call against the title's {p['versus_ns']:.2f} ns "
                     f"(docs/perf/archive/{p['archive']}). " + r.get('note', '')).strip()


def build_xdk(sdk, known, native):
    seed = load_json(DB / 'xdk_seed.json', {'functions': []})
    rows = []
    seeded = {f['name'] for f in seed['functions']}
    for name, e in coverage.sdk_exports(sdk).items():
        if e['ordinal'] is None and name.startswith(XDK_PREFIXES) and name not in seeded:
            rows.append({'name': name, 'library': xdk_library(name), 'any360': 'native' if name in native.get('xdk', []) else
                         'reference' if e['state'] == 'implemented' else 'todo', 'titles': {},
                         'note': 'hooked by name in the reference runtime' if e['state'] == 'implemented' else 'stubbed by name in the reference runtime'})
    for f in seed['functions']:
        rows.append({'name': f['name'], 'library': f['library'], 'any360': 'native' if f['name'] in native.get('xdk', []) else
                     f.get('any360', 'todo'), 'titles': f.get('titles', {}), 'note': f.get('note', ''),
                     **({'engine': f['engine']} if 'engine' in f else {})})
    mark_title_code(rows, title_code_getters(), json.loads(PERF_FUNCTIONS.read_text(encoding='utf-8')))
    rows.sort(key=lambda r: (r['library'], r['name']))
    unnamed = {}
    for t, k in known.items():
        unnamed[t] = {n: m['functions'] for n, m in k['inventory'].get('modules', {}).items() if m.get('kind') == 'library'}
    return rows, unnamed


def title_summary(t, k, calls, sites, unnamed):
    """What a title needs and how much of it Any360 provides: imports, call sites, and the MVP (every system call except
    the graphics and audio ones native, so the title runs on any360::sys with only those left to the reference)."""
    mine = [r for r in calls if t in r['titles']]
    sys_calls = [r for r in mine if not r['gfx_audio']]

    def done(r):
        return r['any360'] in ('native', 'ported')

    out = {'imports': len(mine), 'imports_native': sum(1 for r in mine if done(r)),
           'mvp_total': len(sys_calls), 'mvp_native': sum(1 for r in sys_calls if done(r)),
           'mnemonics': len(k['coverage'].get('instructions', [])),
           'instructions': sum(i['count'] for i in k['coverage'].get('instructions', [])),
           'sdk': k['coverage'].get('sdk', {}).get('version', ''), 'unnamed_library_functions': sum(unnamed.get(t, {}).values()),
           'source': k['config'].get('source', ''), 'description': k['config'].get('description', '')}
    if t in sites:
        out['sites'] = sum(r['sites'].get(t, 0) for r in mine if r['kind'] != 'message')
        out['sites_native'] = sum(r['sites'].get(t, 0) for r in mine if r['kind'] != 'message' and done(r))
        out['mvp_sites'] = sum(r['sites'].get(t, 0) for r in sys_calls if r['kind'] != 'message')
        out['mvp_sites_native'] = sum(r['sites'].get(t, 0) for r in sys_calls if r['kind'] != 'message' and done(r))
    return out


def main():
    known = titles()
    sdk = next((Path(k['config']['sdk']) for k in known.values() if k['config'].get('sdk') and Path(k['config']['sdk']).exists()), None)
    if not sdk:
        sys.exit('no title names an existing SDK (titles/<title>/pipeline.json "sdk")')
    native = load_json(NATIVE, {'system_calls': [], 'instructions': [], 'xdk': []})
    # What layer/sys provides: every ANY360_SYS_EXPORT(name) of its PowerPC export table and every
    # ANY360_SYS_VARIABLE(name) of its variable table (verified by sys_io_tests and sys_object_tests).
    for path in (ROOT / 'layer' / 'sys' / 'ppc').glob('*.cpp'):
        native.setdefault('system_calls', []).extend(re.findall(r'ANY360_SYS_(?:EXPORT|VARIABLE)\((\w+)\)', path.read_text(encoding='utf-8')))
    native['system_calls'].extend(re.findall(r'^ANY360_UNKNOWN_(?:CALL|KEEP)\((\w+),', UNKNOWN.read_text(encoding='utf-8'), re.M))
    calls = build_system_calls(sdk, known, native)
    sites = call_sites(known)
    for r in calls:
        r['sites'] = r.pop('message_sites') if r['kind'] == 'message' else {t: sites[t][r['name']] for t in sites if sites[t][r['name']]}
        r['gfx_audio'] = is_gfx_audio(r)
    instructions = build_instructions(sdk, known, native)
    xdk, unnamed = build_xdk(sdk, known, native)
    reference_sdk = next((k['config']['reference_sdk'] for k in known.values()
                          if k['config'].get('reference_sdk') and Path(k['config']['reference_sdk']).exists()), None)
    gpu = gpu_units.build(reference_sdk)
    DB.mkdir(exist_ok=True)

    def count(rows, key):
        return dict(Counter(r[key] for r in rows))

    summary = {
        'date': date.today().isoformat(), 'reference': {'sdk': 'ReXGlue', 'version': coverage.sdk_version(sdk)},
        'titles': {t: title_summary(t, k, calls, sites, unnamed) for t, k in known.items()},
        'system_calls': {'total': len(calls), 'used': sum(1 for r in calls if r['titles']), 'any360': count(calls, 'any360'),
                         'proof': dict(Counter(r['proof'] for r in calls if 'proof' in r)),
                         'reference': count(calls, 'reference'), 'libraries': dict(Counter(r['library'] for r in calls))},
        'instructions': {'total': len(instructions), 'used': sum(1 for r in instructions if r['titles']),
                         'any360': count(instructions, 'any360'), 'reference': count(instructions, 'reference')},
        'xdk': {'total': len(xdk), 'any360': count(xdk, 'any360'), 'unnamed_by_title': unnamed},
        'gpu': {'total': len(gpu), 'state': count(gpu, 'state')},
    }
    (DB / 'system_calls.json').write_text(json.dumps(calls, indent=0, separators=(',', ':')) + '\n', encoding='utf-8')
    (DB / 'instructions.json').write_text(json.dumps(instructions, indent=0, separators=(',', ':')) + '\n', encoding='utf-8')
    (DB / 'xdk.json').write_text(json.dumps(xdk, indent=1) + '\n', encoding='utf-8')
    (DB / 'gpu.json').write_text(json.dumps(gpu, indent=0, separators=(',', ':')) + '\n', encoding='utf-8')
    (DB / 'summary.json').write_text(json.dumps(summary, indent=1) + '\n', encoding='utf-8')
    s = summary['system_calls']
    print(f"db: {s['total']} system calls ({s['used']} used by {len(known)} titles; any360 {s['any360']}; reference {s['reference']}); "
          f"{summary['instructions']['total']} instruction ids ({summary['instructions']['reference']}); {len(xdk)} named XDK functions; {len(gpu)} GPU units ({summary['gpu']['state']})")


if __name__ == '__main__':
    main()
