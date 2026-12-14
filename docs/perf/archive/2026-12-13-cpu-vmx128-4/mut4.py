import subprocess
import sys
from pathlib import Path

root = Path('F:/Any360/any360-cpu-vmx128-p2')
src = root / 'tools' / 'ppc_translate.py'
model = root / 'layer' / 'xdk' / 'include' / 'any360' / 'xdk' / 'ppc_model.h'
MUTANTS = [
    (src, "'vaddubs': ('adds_epu8', 'u8')", "'vaddubs': ('adds_epi8', 'u8')"),
    (src, "'vmaxsw': ('max_epi32', 's32')", "'vmaxsw': ('max_epu32', 's32')"),
    (src, "'vsubuhm': ('sub_epi16', 'u16')", "'vsubuhm': ('sub_epi8', 'u16')"),
    (src, "f'_mm_unpack{half}_{width}({si(vb)}, {si(va)})'", "f'_mm_unpack{half}_{width}({si(va)}, {si(vb)})'"),
    (src, "mask = f'_mm_set1_epi8(char(0x{15 - (uimm & 15):X}))'", "mask = f'_mm_set1_epi8(char(0x{uimm & 15:X}))'"),
    (src, "halves = base.endswith('h') or (name.endswith('128') and va == 96)", "halves = base.endswith('h') or name.endswith('128')"),
    (src, "source = si(vb) if base[4] == 'l' else", "source = si(vb) if base[4] == 'h' else"),
    (src, "'vrfip': 'POS_INF', 'vrfim': 'NEG_INF'", "'vrfip': 'NEG_INF', 'vrfim': 'POS_INF'"),
    (src, "f'_mm_packs_epi32({si(vb, \"s32\")}, {si(va, \"s32\")})'", "f'_mm_packs_epi32({si(va, \"s32\")}, {si(vb, \"s32\")})'"),
    (src, "_mm_set1_epi16(0xFF))'", "_mm_set1_epi16(0x1FF))'"),
    (src, "f'ea = ({index}) & ~0x1;', f'Store16(base, ea, {v}.u16[7 - ((ea & 0xF) >> 1)]);'", "f'ea = ({index}) & ~0x1;', f'Store16(base, ea, {v}.u16[(ea & 0xF) >> 1]);'"),
    (model, "_mm_set_epi64x(0, 7)", "_mm_set_epi64x(0, 15)"),
    (model, "return _mm_xor_si128(bias, _mm_avg_epu8(", "return _mm_xor_si128(_mm_setzero_si128(), _mm_avg_epu8("),
    (model, "return _mm_cmpgt_epi16(_mm_xor_si128(a, bias), _mm_xor_si128(b, bias));", "return _mm_cmpgt_epi16(a, b);"),
    (model, "p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(6.9315308e-1f));", "p = _mm_add_ps(_mm_mul_ps(p, f), _mm_set1_ps(6.9315307e-1f));"),
    (model, "for (float& lane : lanes) lane = log2f(lane);", "for (float& lane : lanes) lane = std::log2(double(lane));"),
]
build = sys.argv[1]
results = []
for i, (path, old, new) in enumerate(MUTANTS):
    text = path.read_bytes()
    assert text.count(old.encode()) == 1, (i, old)
    try:
        path.write_bytes(text.replace(old.encode(), new.encode()))
        r = subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', build, '-S',
                            'F:/Crackdown/scratch/cpu-vmx128', '-Target', 'cpu_isa_tests', '-NoConfigure'],
                           capture_output=True, text=True)
        out = Path('F:/Crackdown/scratch/cpu-vmx128/p2_cpu_isa_tests.txt').read_text(encoding='utf-8-sig', errors='replace')
        failed = [l for l in out.splitlines() if l.startswith('FAILED')]
        built = 'exit=0' in r.stdout
        verdict = 'caught' if failed else ('build failed' if not built else 'MISSED')
        results.append(f'{i:2} {verdict:12} {path.name}: {old[:60]} -> {new[:60]}' + (f'  [{failed[0][:70]}]' if failed else ''))
    finally:
        path.write_bytes(text)
    print(results[-1], flush=True)
