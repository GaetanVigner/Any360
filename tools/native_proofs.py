#!/usr/bin/env python3
"""The proofs that an Any360 native is right in a title (db/native_proofs.json, hand-written, one entry a line).

`proofs`: a run that compared the native with the title's own code, 0 different. An entry's key is (title, address).
  native     its name in db/xdk.json; `address` the one db/xdk.json gives it in `title` ("copy": true for another copy
             of the function in that title)
  kind       verify (in game, any360_xdk_verify), selftest (a case of --any360_d3d_selftest) or own_code (a test on the
             title's own code outside the game)
  count      a verify's only: "address" (a count for each bound address, Any360 0.1.1324 on) or "only" (one bound
             address under the handler's count); a count shared by several addresses proves none of them
  compared   the calls compared, declined ones left out, above 0
  declined   the calls the native left to the title's code, or "unknown"
  different  0
  version    the Any360 version the run was on, or "unknown"; `date` the run's day; `evidence` its log or archive
  settings   the switches the run needed (optional); `speed` the native's speed against the title's code measured in
             the same run (optional)

`findings`: what is known against a native in a title: `kind` wrong (a result differs), slower (under 1x), trap (what a
port has to know before binding it); `fixed` the version that fixed it, or "no"; `note`; `evidence`; `address` when the
source gives it. `compared`, `different` and `speed` when they were measured. A trap's title may be "any".

    python -I tools/native_proofs.py                   checks the file
    python -I tools/native_proofs.py --add <file>      adds the proofs of a JSON file (an object, or a list of them),
                                                       each in its place, and checks the file
    python -I tools/native_proofs.py --add-finding <file>
"""
import argparse
import datetime
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROOFS = ROOT / 'db' / 'native_proofs.json'
BINDINGS = ROOT / 'db' / 'native_bindings.json'
XDK = ROOT / 'db' / 'xdk.json'
TITLES = ROOT / 'titles'

PROOF_FIELDS = ('native', 'title', 'address', 'kind', 'compared', 'declined', 'different', 'version', 'date', 'evidence')
PROOF_OPTIONAL = ('count', 'copy', 'settings', 'speed')
FINDING_FIELDS = ('native', 'title', 'kind', 'fixed', 'note', 'evidence')
FINDING_OPTIONAL = ('address', 'compared', 'different', 'speed', 'copy')
ORDER = ('native', 'title', 'address', 'copy', 'kind', 'count', 'compared', 'declined', 'different', 'speed', 'version',
         'date', 'settings', 'fixed', 'note', 'evidence')
KINDS = ('verify', 'selftest', 'own_code')
FINDINGS = ('wrong', 'slower', 'trap')
COUNTS = ('address', 'only')
COUNT_BY_ADDRESS = (0, 1, 1324)
# The handlers whose verify counts by kind only (CountedByAddress, layer/host/rexglue/src/xdk_natives.cpp), and the
# d3d_draw handlers (ANY360_D3D_BIND), which the verify does not compare.
NOT_COMPARED = ('XMemCreateDecompressionContext', 'XMemResetDecompressionContext', 'XMemDestroyDecompressionContext',
                'XapiSwitchToFiber', 'XapiDeleteFiber', 'XapiConvertFiberToThread', 'D3dGpuWaitStep',
                'XapiSetEvent', 'XapiResetEvent', 'XapiPulseEvent', 'XapiReleaseSemaphore',
                'XapiReleaseMutex', 'XapiCloseHandle', 'XapiWaitForSingleObject', 'XapiWaitForSingleObjectEx',
                'XapiSleep', 'XapiSleepEx', 'XapiSwitchToThread', 'XapiCancelOverlapped',
                'XapiSetLastNtError', 'XapiCreateEventA', 'XapiUserGetXuid', 'XapiUserCheckPrivilege', 'XapiDebugBreak',
                'XapiMultiByteToWideChar',
                'CrtVectorConstructorIterator', 'CrtVectorDestructorIterator', 'XapiGetProcessHeap',
                'LuaIndex2Adr', 'LuaHGetStr', 'LuaTGetTm',
                'LuaBarrierF', 'LuaLinkUpvalue')


def version(text):
    m = re.fullmatch(r'(\d+)\.(\d+)\.(\d+)', str(text))
    return tuple(int(g) for g in m.groups()) if m else None


def whole(value):
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def speed_ok(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and value > 0


def is_date(text):
    try:
        return bool(re.fullmatch(r'\d{4}-\d{2}-\d{2}', str(text))) and bool(datetime.date.fromisoformat(text))
    except ValueError:
        return False


def not_verified(binding):
    """Whether the in-game verify says nothing of a native: its handlers are d3d_draw's or in NOT_COMPARED."""
    lines = binding.get('bind', [])
    return bool(lines) and all('ANY360_D3D_BIND(' in line or any(re.search(rf'\b{h}\b', line) for h in NOT_COMPARED)
                               for line in lines)


def problems(data, natives, titles, bindings):
    """What is wrong with the file's content: natives {name: {title: address}}, titles the known ones, bindings
    {name: its entry of db/native_bindings.json}."""
    out, seen = [], {}
    for e in data.get('proofs', []):
        where = f"{e.get('native', '?')} / {e.get('title', '?')} {e.get('address', '')}".rstrip()

        def bad(text):
            out.append(f'proof {where}: {text}')
        missing = [f for f in PROOF_FIELDS if f not in e]
        extra = [f for f in e if f not in PROOF_FIELDS + PROOF_OPTIONAL]
        if missing or extra:
            bad(('no ' + ', '.join(missing) if missing else '') + ('; ' if missing and extra else '')
                + ('unknown field ' + ', '.join(extra) if extra else ''))
            continue
        check_target(e, natives, titles, bad)
        if e['kind'] not in KINDS:
            bad(f"kind {e['kind']!r}")
        if not whole(e['compared']) or e['compared'] == 0:
            bad('no call compared')
        if e['different'] != 0:
            bad(f"{e['different']} different: a finding, not a proof")
        if e['declined'] != 'unknown' and not whole(e['declined']):
            bad(f"declined {e['declined']!r}")
        if e['version'] != 'unknown' and version(e['version']) is None:
            bad(f"version {e['version']!r}")
        if not is_date(e['date']):
            bad(f"date {e['date']!r}")
        if not str(e['evidence']).strip():
            bad('no evidence')
        if 'speed' in e and not speed_ok(e['speed']):
            bad(f"speed {e['speed']!r}")
        if 'settings' in e and not (isinstance(e['settings'], list) and e['settings']):
            bad('settings: a list of switches, or left out')
        if (e['kind'] == 'verify') != ('count' in e):
            bad('count is for a verify, and a verify needs it')
        elif e['kind'] == 'verify':
            if e['count'] not in COUNTS:
                bad(f"count {e['count']!r}: a shared count proves no address")
            elif e['count'] == 'address' and (version(e['version']) or COUNT_BY_ADDRESS) < COUNT_BY_ADDRESS:
                bad(f"no count by address before 0.1.1324 ({e['version']})")
            if not_verified(bindings.get(e['native'], {})):
                bad('the verify does not compare this handler')
        key = (e['title'], str(e['address']).upper(), e['kind'], e['version'])
        if key in seen:
            bad(f'entered twice ({seen[key]})')
        seen[key] = e['native']
    for e in data.get('findings', []):
        where = f"{e.get('native', '?')} / {e.get('title', '?')} {e.get('address', '')}".rstrip()

        def bad(text):
            out.append(f'finding {where}: {text}')
        missing = [f for f in FINDING_FIELDS if not str(e.get(f, '')).strip()]
        extra = [f for f in e if f not in FINDING_FIELDS + FINDING_OPTIONAL]
        if missing or extra:
            bad(('no ' + ', '.join(missing) if missing else '') + ('; ' if missing and extra else '')
                + ('unknown field ' + ', '.join(extra) if extra else ''))
            continue
        if e['kind'] not in FINDINGS:
            bad(f"kind {e['kind']!r}")
        if e['title'] == 'any' and e['kind'] == 'trap':
            if e['native'] not in natives:
                bad('not in db/xdk.json')
        else:
            check_target(e, natives, titles, bad)
        if e['fixed'] != 'no' and version(e['fixed']) is None:
            bad(f"fixed {e['fixed']!r}: a version or \"no\"")
        if 'different' in e and not (whole(e['different']) and whole(e.get('compared')) and e['different'] <= e['compared']):
            bad('different needs compared, at least as many')
        if 'speed' in e and not speed_ok(e['speed']):
            bad(f"speed {e['speed']!r}")
        if e['kind'] == 'slower' and 'speed' in e and speed_ok(e['speed']) and e['speed'] >= 1:
            bad(f"{e['speed']}x is not slower")
    return out


def check_target(e, natives, titles, bad):
    if e['native'] not in natives:
        return bad('not in db/xdk.json')
    if e['title'] not in titles:
        return bad('no such title in titles/')
    if 'address' not in e:
        return None
    if not re.fullmatch(r'0x[0-9A-F]{8}', str(e['address'])):
        return bad('address: 0x and 8 upper-case hexadecimal digits')
    known = natives[e['native']].get(e['title'])
    if known is None:
        return None if e.get('copy') else bad('db/xdk.json has no address for it in this title')
    if (known.upper() == e['address'].upper()) == bool(e.get('copy')):
        return bad(f'db/xdk.json has it at {known}' + ('' if e.get('copy') else ' ("copy": true for another copy)'))
    return None


def load(path):
    return json.loads(path.read_text(encoding='utf-8'))


def natives_of(rows):
    return {r['name']: r['titles'] for r in rows}


def repository_problems(data=None):
    bindings = {b['native']: b for b in load(BINDINGS)['natives']} if BINDINGS.exists() else {}
    return problems(data or load(PROOFS), natives_of(load(XDK)), {p.name for p in TITLES.iterdir() if p.is_dir()}, bindings)


def dump(data):
    """The file as it is kept: one entry a line, by native, title and address."""
    def line(e):
        return '  ' + json.dumps({k: e[k] for k in ORDER if k in e}, ensure_ascii=False)

    def key(e):
        return e['native'].lower(), e['title'], str(e.get('address', '')), e['kind'], str(e.get('version', ''))
    parts = []
    for name in ('proofs', 'findings'):
        entries = sorted(data.get(name, []), key=key)
        parts.append(f' "{name}": [\n' + ',\n'.join(line(e) for e in entries) + ('\n ]' if entries else ' ]'))
    return '{\n "_comment": ' + json.dumps(data['_comment'], ensure_ascii=False) + ',\n' + ',\n'.join(parts) + '\n}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--add', metavar='FILE', help='a JSON file: a proof to add, or a list of them')
    parser.add_argument('--add-finding', metavar='FILE', help='the same for findings')
    args = parser.parse_args()
    data = load(PROOFS)
    for name, file in (('proofs', args.add), ('findings', args.add_finding)):
        if file:
            entries = json.loads(Path(file).read_text(encoding='utf-8-sig'))
            data[name] += entries if isinstance(entries, list) else [entries]
    found = repository_problems(data)
    if found:
        print('\n'.join(found))
        return 1
    if args.add or args.add_finding:
        PROOFS.write_bytes((dump(data)).encode('utf-8'))
    print(f"{len(data['proofs'])} proofs, {len(data['findings'])} findings: right")
    return 0


if __name__ == '__main__':
    sys.exit(main())
