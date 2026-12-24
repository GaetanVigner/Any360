"""LIMITS.md for the XeCrypt digests from host_crypt_bench runs (the 100x-or-limit rule, docs/perf/README.md).

A message's blocks hash one after the other and each block's rounds are a chain, so a digest's lower bound is its
calls' floor plus its blocks times one block's critical path:
  - SHA-1: 20 sha1rnds4, SHA-256: 32 sha256rnds2, each at the latency the bench measures on the pinned core;
  - MD5: 64 steps at 1 cycle an ALU operation: 5 for F and I (and, xor / or, xor, then add, rotate, add), 4 for G and H
    (the other operands of the step do not wait on the previous one): 288 cycles a block;
  - SHA-512 (no SHA-512 instructions on this processor): the round's scalar work, 22 ALU operations (Sigma1, Ch, Sigma0,
    Maj with one xor shared with the next round, 6 adds; the message schedule left to the vector unit), on 4 ALUs: 5.5
    cycles a round, 440 a block (the dependency chain, 4 cycles a round, is shorter);
  - HMAC: the key's pad states are kept for a repeated key, so a call hashes its inner blocks after the pad block and
    one outer block; a new key adds the inner pad's block (the outer pad's block does not wait on the message).
  - DES-CBC encryption (each block waits on the last): the XOR with the previous block, IP and FP (five swaps of
    four dependent operations each), and 16 rounds of rotate + XOR, shift + mask, a table load (the L1 latency the
    bench measures), three ORs and the XOR into the other half: 41 + 16 x (8 + load) cycles a block;
  - DES-CBC decryption (the blocks do not wait on each other): 112 cycles a block on 4 ALUs (24 operations a round,
    the subkeys' spread taken as free, 60 for IP and FP), one block's chain for a single block;
  - XeCryptBnQwNeModMul on n words (Montgomery): 2 n^2 64 x 64 -> 128-bit multiplies at one a cycle;
  - XeCryptBnQwBeSigFormat: one SHA-1 block, then RC4's 256 key-schedule steps (two stores each, on 2 store ports)
    and 235 bytes (three stores each).
Blocks count the padding: (n + 9 + 63) / 64, and (n + 17 + 127) / 128 for SHA-512. The cycle calibration holds to
about 3% (a chain of 3-cycle imul reads 3.05, of 4-cycle MD5 steps 3.9), so a row within 3% under its bound is at it.
  python -I tools/crypt_limits.py <archive folder>   (writes <folder>/LIMITS.md; fails if a row is under its bound)
"""
import pathlib
import re
import sys

NUMBER = r'([0-9.]+)'
ROW = re.compile(rf'^  (.+?)\s+\|\s+([0-9]+) B \|\s+{NUMBER} \|')
CYCLE = re.compile(rf'{NUMBER} ns a core cycle')
LATENCY = re.compile(rf'sha1rnds4 {NUMBER} cycles, sha256rnds2 {NUMBER} cycles(?:, L1 load {NUMBER} cycles)?')
TOLERANCE = 0.97
NEAR = 1.15
# Why a row stays above NEAR x its bound: what the measures show takes the time beyond the bound's resource.
REASONS = {
    'XeCryptSha': 'per call beyond the chain: the final block assembled (padding, length) and the digest stored, about '
                  '20 ns (the 0-byte row less one block)',
    'XeCryptSha256': 'as XeCryptSha: about 21 ns a call beyond the chain',
    'XeCryptHmacShaVerify': 'as XeCryptSha, twice (inner and outer digest), and the pad state lookup',
    'HmacSha Init+Update+Final (0xB0)': 'three calls, each loading and storing the guest state, and the final block as '
                                        'XeCryptSha',
    'XeCryptHmacSha (new key each call)': 'the pad states derived (two key blocks XORed and kept) beside the chain',
    'XeCryptHmacMd5 (new key each call)': 'the pad states derived (two key blocks XORed and kept) beside the chain',
    'XeCryptSha512 Init+Update+Final': 'ALU ports: the compiled round is 22 ALU operations (6 rorx, 8 xor, 6 add, 2 and), '
                                       'the rounds alone run at 552 cycles a block (80% of 4 ALUs), the message schedule '
                                       '(SSE, two words a step: sigma1 needs w[i-2], so AVX2 cannot take four) adds about '
                                       '100; three calls on a guest state',
    'XeCryptDesCbc': 'open: 18.9 cycles a round measured against 12.7 counted (eight loads on 3 load ports, the '
                     'extraction), not yet traced',
    'XeCryptDesCbc decrypt': 'open: two blocks interleaved on subkeys spread once a call; four blocks not yet tried',
    'XeCryptBnQwNeModMul': 'open: 6.8 cycles a word step against 2 (two carry chains of add/adc beside the multiplies); '
                           'mulx / adcx / adox not yet written',
    'XeCryptBnQwBeSigFormat': 'open: RC4 over a 256-entry state, each swap a store the next steps may load (store-to-load '
                              'forwarding), not yet traced',
    'XeKeysGetKeyProperties': '',
    'XeCryptDesEcb': 'as XeCryptDesCbc: the round above its count, and the schedule\'s 128 bytes loaded each call',
    'XeCryptDes3Cbc': 'as XeCryptDesCbc (the same round, 48 of them a block)',
    'XeCryptDes3Cbc decrypt': 'as XeCryptDesCbc decrypt (two blocks interleaved on spread subkeys)',
    'XeCryptDesKey (0x80)': 'open: the rotations and table loads not yet traced',
    'XeCryptDes3Key (0x180)': 'open: as XeCryptDesKey, three times',
    'Md5 Init+Update/64+Final (0x54)': 'a call per 64 bytes, each loading and storing the guest state',
    'XeCryptBnDwLePkcs1Format': 'the 20-byte reversed digest stored a byte at a time',
    'XeCryptBnQw_Copy': 'the host\'s memmove, which the host row times alone at the same speed',
    'XeKeysGetConsoleID': 'about 1 ns over the empty call: two fixed copies (5 and 12 bytes) through the guest mapping',
    'XeKeysGetConsoleType': 'about 1 ns over the empty call: one store through the guest mapping',
}
FLOOR = re.compile(rf'empty call through the same loop {NUMBER} ns')


def blocks64(n):
    return (n + 9 + 63) // 64


def blocks128(n):
    return (n + 17 + 127) // 128


def model(name, n, sha1, sha256, load):
    """(calls, chain blocks, cycles a block, the block's name) of a row."""
    if name == 'XeCryptSha':
        return 1, blocks64(n), 20 * sha1, f'20 sha1rnds4 x {sha1:.2f}'
    if name == 'XeCryptSha256':
        return 1, blocks64(n), 32 * sha256, f'32 sha256rnds2 x {sha256:.2f}'
    if name == 'XeCryptMd5':
        return 1, blocks64(n), 288, 'MD5 288'
    if name == 'XeCryptSha512 Init+Update+Final':
        return 3, blocks128(n), 440, 'SHA-512 440'
    if name == 'XeCryptHmacMd5':
        return 1, blocks64(64 + n), 288, 'MD5 288'
    if name == 'XeCryptHmacMd5 (new key each call)':
        return 1, blocks64(64 + n) + 1, 288, 'MD5 288'
    if name in ('XeCryptHmacShaVerify',):
        return 1, blocks64(64 + n), 20 * sha1, f'20 sha1rnds4 x {sha1:.2f}'
    if name == 'HmacSha Init+Update+Final (0xB0)':
        return 3, blocks64(64 + n), 20 * sha1, f'20 sha1rnds4 x {sha1:.2f}'
    if name == 'XeCryptHmacSha (new key each call)':
        return 1, blocks64(64 + n) + 1, 20 * sha1, f'20 sha1rnds4 x {sha1:.2f}'
    if name == 'XeCryptDesCbc':
        return 1, n // 8, 41 + 16 * (8 + load), f'41 + 16 x (8 + load {load:.2f})'
    if name == 'XeCryptDesCbc decrypt':
        if n <= 8:
            return 1, n // 8, 41 + 16 * (8 + load), f'41 + 16 x (8 + load {load:.2f})'
        return 1, n // 8, 112, '112 on 4 ALUs'
    if name == 'XeCryptBnQwNeModMul':
        words = n // 8
        return 1, 1, 2 * words * words, f'2 x {words}^2 multiplies'
    if name == 'XeCryptBnQwBeSigFormat':
        return 1, 1, 20 * sha1 + 256 + 235 * 1.5, f'20 sha1rnds4 x {sha1:.2f} + 256 + 235 x 1.5 stores'
    if name == 'XeKeysGetKeyProperties':
        return 1, 1, load, f'1 load {load:.2f}'
    if name == 'Md5 Init+Update/64+Final (0x54)':
        return 2 + (n + 63) // 64, blocks64(n), 288, 'MD5 288'
    if name == 'XeCryptDesEcb':
        return 1, 1, 41 + 16 * (8 + load), f'41 + 16 x (8 + load {load:.2f})'
    if name == 'XeCryptDes3Cbc' or (name == 'XeCryptDes3Cbc decrypt' and n <= 8):
        return 1, n // 8, 41 + 48 * (8 + load), f'41 + 48 x (8 + load {load:.2f})'
    if name == 'XeCryptDes3Cbc decrypt':
        return 1, n // 8, 336, '3 x 112 on 4 ALUs'
    if name in ('XeCryptDesKey (0x80)', 'XeCryptDes3Key (0x180)'):
        keys = 1 if n == 8 else 3
        return 1, keys, 40, '120 table loads at 3 a cycle'
    if name == 'XeCryptBnQwNeModInv':
        return 0, 1, 31, 'the loop\'s chain: 2 + 4 x (imul 3 + sub 1 + imul 3) + or 1'
    if name in ('XeCryptBnQw_Copy', 'XeCryptBnDwLePkcs1Format'):
        return 1, 1, n / 64, f'{n} bytes stored at 64 a cycle'
    if name in ('XeKeysGetConsoleID', 'XeKeysGetConsoleType'):
        return 1, 0, 0, ''
    return None


def least(values):
    """The least reading, leaving out any more than 10% under the median of the runs (a chain timed against a clock
    that moved: the rows of that run are no faster)."""
    middle = sorted(values)[len(values) // 2]
    return min(v for v in values if v >= 0.9 * middle)


def main():
    folder = pathlib.Path(sys.argv[1])
    best, ns_cycle, sha1, sha256, loads, floor = {}, [], [], [], [], []
    runs = sorted(folder.glob('host_crypt_bench_run*.txt'))
    clocks = {}
    for path in runs:
        m = CYCLE.search(path.read_text(encoding='utf-8', errors='replace'))
        if m:
            clocks[path] = float(m.group(1))
    fastest = min(clocks.values()) if clocks else 0
    # A run whose clock fell more than 10% below the fastest run's (the core slowed during it) gives no latencies.
    kept = [path for path in runs if path in clocks and clocks[path] <= 1.1 * fastest]
    for path in kept:
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            for pattern, into in ((CYCLE, ns_cycle), (FLOOR, floor)):
                m = pattern.search(line)
                if m:
                    into.append(float(m.group(1)))
            m = LATENCY.search(line)
            if m:
                sha1.append(float(m.group(1))), sha256.append(float(m.group(2)))
                if m.group(3):
                    loads.append(float(m.group(3)))
            m = ROW.match(line)
            if m and not line.startswith('  row'):
                key = (m.group(1).strip(), int(m.group(2)))
                best[key] = min(best.get(key, 1e30), float(m.group(3)))
    if not best:
        sys.exit('crypt_limits: no host_crypt_bench_run*.txt rows')
    cycle, call = min(ns_cycle), min(floor)
    l1, l2 = least(sha1), least(sha256)
    load = least(loads) if loads else 4.0
    lines = ['# XeCrypt digests: lower bounds', '',
             f'From {len(kept)} of {len(runs)} host_crypt_bench runs (tools/crypt_limits.py; a run whose clock fell more '
             f'than 10% below the fastest run\'s is left out): '
             f'{cycle:.3f} ns a core cycle (the fastest clock), sha1rnds4 {l1:.2f}, sha256rnds2 {l2:.2f} and an L1 load '
             f'{load:.2f} cycles of latency (the least over the runs, any more than 10% under their median left out), an empty call '
             f'{call:.2f} ns. Bound = calls x the empty call + chain blocks x one block\'s critical path (cycles).', '',
             '| Function | Measure | Any360 (ns) | Bound (ns) | Basis |', '|---|---|---|---|---|']
    under = []
    for (name, n), measured in sorted(best.items()):
        found = model(name, n, l1, l2, load)
        if not found:
            continue
        calls, chain, per_block, block = found
        bound = calls * call + chain * per_block * cycle
        basis = f'{calls} x {call:.2f} ns' + (f' + {chain} x ({block}) cycles' if chain else '')
        if measured > NEAR * bound and REASONS.get(name):
            basis += f'; {measured / bound:.2f}x the bound: {REASONS[name]}'
        lines.append(f'| {name} | {n} bytes, without the ABI | {measured:.1f} | {bound:.1f} | {basis} |')
        if measured < bound * TOLERANCE:
            under.append(f'{name} {n} B: {measured:.1f} < {bound:.1f}')
    (folder / 'LIMITS.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(f'crypt_limits: {len(lines) - 6} rows to {folder / "LIMITS.md"}')
    if under:
        sys.exit('crypt_limits: rows under their bound: ' + '; '.join(under))


if __name__ == '__main__':
    main()
