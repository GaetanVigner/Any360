"""Finds XAPI SwitchToThread (NtYieldExecution, then status != STATUS_NO_YIELD_PERFORMED) in each title's generated
code by its instructions with operands, and lists its callers and whether they read r3 afterwards."""
import json
import re
import sys
from pathlib import Path

TITLES = {
    'fable2': ['F:/Fable2/Fable2Rewrite/generated/default'],
    'simpsons': ['F:/The simpsons/recomp-sys/simpsons/generated/default'],
    'crackdown': ['F:/Crackdown/crackdown-any360-sys/generated/default'],
    'tdu': ['F:/TDU/TDURewrite/generated/default'],
    'codbo': ['F:/COD BO/CoDBoRewrite/generated/default'],
    'mirrorsedge': ['F:/Mirrorsedge/MirrorsEdgeRewrite/generated/default'],
    'splitsecond': ['F:/Split-Second/SplitSecondRewrite/generated/default', 'F:/Split-Second/SplitSecondRewrite/generated/skipper', 'F:/Split-Second/SplitSecondRewrite/generated/splitsecond1'],
    'svr2009': ['F:/WWE SmackDown vs. Raw 2009/SvR2009Rewrite/generated/default'],
    'gta4': ['F:/GTA4/GTA4Rewrite/generated/default'],
    'forza2': ['F:/Forza2/Forza2Rewrite/generated/default'],
    'farcry3': ['F:/FarCry3/FarCry3Rewrite/generated/default'],
    'burnoutparadise': ['F:/BurnoutParadise/BurnoutParadiseRewrite/generated/default', 'F:/BurnoutParadise/BurnoutParadiseRewrite/generated/burnoutupdate'],
    'nfs-mw': ['F:/NFSMW/NFSMostWantedRewrite/generated/default'],
}
FUNC = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL)\((?:__imp__)?sub_([0-9A-Fa-f]{8})\)', re.M)
INSN = re.compile(r'^\s*// (.+)$', re.M)
YIELD_CALL = re.compile(r'__imp__NtYieldExecution\(')


def bodies(folder):
    for path in sorted(Path(folder).glob('*_recomp.*.cpp')):
        text = path.read_text(encoding='utf-8', errors='replace')
        starts = [(m.start(), int(m.group(1), 16)) for m in FUNC.finditer(text)]
        for i, (start, address) in enumerate(starts):
            end = starts[i + 1][0] if i + 1 < len(starts) else len(text)
            yield path, address, text[start:end]


def normalize(insns):
    return [re.sub(r'0x[0-9a-f]+', 'ADDR', i.strip()) for i in insns]


def main():
    out = {}
    for title, folders in TITLES.items():
        found = []
        yielders = []
        all_bodies = []
        for folder in folders:
            for path, address, body in bodies(folder):
                all_bodies.append((path, address, body))
                if YIELD_CALL.search(body):
                    insns = INSN.findall(body)
                    yielders.append((address, len(insns)))
                    if len(insns) <= 16 and any('ori r11,r11,36' in i for i in insns):
                        found.append((address, normalize(insns), path.parent.name + '/' + path.name))
        callers = {}
        for address, _, _ in found:
            name = f'sub_{address:08X}'
            for path, caller, body in all_bodies:
                for m in re.finditer(re.escape(name) + r'\(ctx', body):
                    after = INSN.findall(body[m.end():m.end() + 2000])[:4]
                    reads_r3 = any(re.search(r'\br3\b', a.split(',', 1)[1] if ',' in a else '') or
                                   (a.split(' ')[0] in ('cmpwi', 'cmplwi', 'mr') and 'r3' in a) for a in after[:3])
                    callers.setdefault(address, []).append((f'{caller:08X}', after[:3]))
        out[title] = {
            'switch_to_thread': [(f'{a:08X}', f) for a, _, f in found],
            'sequences': [s for _, s, _ in found],
            'callers': {f'{k:08X}': v for k, v in callers.items()},
            'other_yielders': [(f'{a:08X}', n) for a, n in yielders if a not in [x for x, _, _ in found]],
        }
        nfiles = len({p for p, _, _ in all_bodies})
        print(title, 'files', nfiles, 'functions', len(all_bodies), [(f'{a:08X}', f) for a, _, f in found], 'callers', {f'{k:08X}': len(v) for k, v in callers.items()},
              'other yielders', len(out[title]['other_yielders']), flush=True)
    Path(sys.argv[1]).write_text(json.dumps(out, indent=1))


main()
