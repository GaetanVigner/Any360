"""cpu-perf: the translated title code's cycles by what the host instruction does.

python -I insn_split.py <dir> <title> [tag]

Reads <dir>/<title>-<tag>.raw.csv (cpu_profile.ps1 -Raw), keeps the samples in the exe's guest functions (sub_XXXXXXXX
and the __save/__rest helpers), disassembles the exe's .text once (llvm-objdump, streamed: only the sampled
instructions and the one before each are kept) and splits the cycles by instruction class. A sample lands on the
instruction after the one that stalled (skid), so each sample is classed by its own instruction and by the previous
one, and both splits are printed.

Classes:
  bswap          bswap / movbe (the byte swap of every guest access)
  window check   compare against 0xE0000000 (or 0xDFFFFFFF), setae/seta/cmov/shl 12 after it: the guest physical window
  ctx load/store a memory operand on the function's context register (its most used base with displacement < 0x1000)
  guest access   a memory operand base+index (guest base + guest address)
  stack          rsp/rbp operands
  fp control     ldmxcsr / stmxcsr / fnstcw / fldcw (PowerPC float mode exactness)
  vector/float   other xmm/ymm instructions
  call/ret/jmp   control transfer (calls to helpers, indirect dispatch)
  alu            the rest (integer arithmetic, compares, moves between registers)
"""
import collections, csv, os, re, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze  # noqa: E402

LINE = re.compile(r'^\s*([0-9a-f]+):\s+(\S+)\s*(.*)$')
FUNC = re.compile(r'^[0-9a-f]+ <(.*)>:$')
MEM = re.compile(r'\[([a-z0-9]+)(?:\s*\+\s*([a-z0-9]+)(?:\*\d)?)?(?:\s*([+-])\s*(0x[0-9a-f]+|\d+))?\]')
GUEST = re.compile(r'^(?:__imp__)?(?:guest_[a-z0-9]+_)?(sub_[0-9A-Fa-f]{8}|__(?:save|rest)(?:gpr|fpr|vmx)\S*)')


def classify(mn, ops, ctxreg):
    if mn in ('bswap', 'movbe'):
        return 'bswap'
    if re.search(r'0xe0000000|0xdfffffff|-0x20000000|-0x20000001', ops):
        return 'window check'
    if mn in ('ldmxcsr', 'stmxcsr', 'vldmxcsr', 'vstmxcsr', 'fnstcw', 'fldcw'):
        return 'fp control'
    if mn.startswith('j') or mn.startswith('call') or mn.startswith('ret'):
        return 'call/ret/jmp'
    m = MEM.search(ops)
    if m:
        base, index = m.group(1), m.group(2)
        if base in ('rsp', 'rbp'):
            return 'stack'
        if index and not index.startswith('0x'):
            return 'guest access'
        if base == ctxreg:
            return 'ctx load/store'
        return 'other memory'
    if 'xmm' in ops or 'ymm' in ops:
        return 'vector/float'
    return 'alu'


def main():
    d, title = sys.argv[1], sys.argv[2]
    tag = sys.argv[3] if len(sys.argv) > 3 else 'p'
    stem = os.path.join(d, f'{title}-{tag}')
    rows = open(stem + '.raw.csv', encoding='ascii').read().split('\n')
    head = rows[0]
    exe = head.split(' exe ', 1)[1].strip()
    exe_base = int(re.search(r'exe_base 0x([0-9A-F]+)', head).group(1), 16)
    ib = analyze.image_base_of(exe)
    cyc = collections.Counter()
    for r in csv.reader(x for x in rows[2:] if x):
        if r[0] == 'sample' and r[5] == 'exe':
            cyc[int(r[2], 16) - exe_base + ib] += int(r[3])
    total_exe = sum(cyc.values())
    # Only the guest functions' samples (names from the PDB); the rex::ppc / simde helpers they call are their own row.
    names = analyze.symbolize(exe, [a - ib for a in cyc], ib)
    helpers = collections.Counter()
    for a in list(cyc):
        n = names.get(a - ib) or ''
        if GUEST.match(n):
            continue
        if re.search(r'rex::ppc|simde|ppc_', n):
            helpers[n.split('(')[0][:70]] += cyc[a]
        del cyc[a]
    import bisect, rexmap
    table = rexmap.load(exe)  # [(host rva, guest address)], sorted
    starts = [ib + h for h, _ in table]
    hot = {}
    for addr in cyc:
        i = bisect.bisect_right(starts, addr) - 1
        if i >= 0 and (i + 1 < len(starts) or addr < starts[i] + 0x10000):
            hot.setdefault(i, set()).add(addr)
    split_at = collections.Counter(); split_prev = collections.Counter(); per_fn = collections.Counter()
    guest_total = 0
    proc = subprocess.Popen([os.path.join(analyze.LLVM, 'llvm-objdump.exe'), '-d', '--no-show-raw-insn',
                             '--no-leading-headers', '-M', 'intel', exe], stdout=subprocess.PIPE, text=True,
                            bufsize=1 << 20, errors='replace')
    cur = -1; lines = []; bases = collections.Counter()

    def flush():
        nonlocal guest_total
        if cur not in hot or not lines:
            return
        want = hot[cur]
        ctxreg = None
        for reg, _ in bases.most_common():
            if reg not in ('rsp', 'rbp', 'rip'):
                ctxreg = reg
                break
        prev = None
        name = f'sub_{table[cur][1]:08X}'
        for addr, mn, ops in lines:
            if addr in want:
                c = cyc[addr]
                guest_total += c
                per_fn[name] += c
                split_at[classify(mn, ops, ctxreg)] += c
                split_prev[classify(prev[0], prev[1], ctxreg) if prev else 'alu'] += c
            prev = (mn, ops)

    lo = starts[0] if starts else 0
    for raw in proc.stdout:
        m = LINE.match(raw)
        if not m:
            continue
        addr = int(m.group(1), 16)
        if addr < lo:
            continue
        i = cur
        if i + 1 < len(starts) and addr >= starts[i + 1]:
            i = bisect.bisect_right(starts, addr) - 1
        if i != cur:
            flush()
            cur = i; lines = []; bases = collections.Counter()
        if cur not in hot:
            continue
        if cur == len(starts) - 1 and addr >= starts[cur] + 0x10000:
            continue  # past the last guest function: host code
        mn = m.group(2); ops = m.group(3).split('#')[0].strip()
        mm = MEM.search(ops)
        if mm and not mm.group(2):
            disp = mm.group(4)
            if disp is None or int(disp, 0) < 0x1000:
                bases[mm.group(1)] += 1
        lines.append((addr, mn, ops))
    flush()
    proc.wait()
    out = [f'{title} {tag}: exe samples {total_exe} cycles; guest functions {guest_total} '
           f'({100.0 * guest_total / max(total_exe, 1):.1f}% of the exe\'s)', '',
           'class            at the sampled instruction   at the one before (skid)']
    for k in sorted(set(split_at) | set(split_prev), key=lambda k: -split_at[k]):
        out.append(f'  {k:16s} {100.0 * split_at[k] / max(guest_total, 1):6.1f}%                    '
                   f'{100.0 * split_prev[k] / max(guest_total, 1):6.1f}%')
    ht = sum(helpers.values())
    out.append('')
    out.append(f'rex::ppc / simde helpers called by them: {100.0 * ht / max(guest_total + ht, 1):.1f}% of guest code + helpers')
    for f, c in helpers.most_common(8):
        out.append(f'  {100.0 * c / max(guest_total + ht, 1):5.2f}%  {f}')
    out.append('')
    out.append('hottest guest functions (% of the guest functions\' cycles):')
    for f, c in per_fn.most_common(20):
        out.append(f'  {100.0 * c / max(guest_total, 1):5.2f}%  {f[:100]}')
    text = '\n'.join(out)
    open(stem + '.insn.txt', 'w', encoding='utf-8').write(text + '\n')
    print(text)


if __name__ == '__main__':
    main()
