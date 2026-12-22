"""cpu-perf: a Deck-shaped launch's CPU breakdown from cpu_profile.ps1 -Raw + the title's log.

python -I analyze.py <dir> <title> [tag]
Writes <dir>/<title>-<tag>.breakdown.txt (+ .json) and prints it.

Shares (the task's split):
  (a) title code: the title's own translated code (game, middleware, XDK libraries but D3D), and rex::ppc helpers
  (b1) D3D runtime: the recompiled XDK D3D runtime (sub_ in its modules.json range) + Any360's D3D/XDK natives
  (b2) command processor: Any360 gfx code on the command processor (PM4 / record decode)
  (r) renderer + GPU driver (gpu-opt-drawpath's)
  (c) waits: wait/sleep/yield system calls and the scheduler's wait code, by the function that asked
  (d) host: ReXGlue runtime, Any360 sys/host binding, Windows/CRT DLLs, audio, timers
"""
import bisect, collections, csv, json, os, re, subprocess, sys

LLVM = r'F:\VisualStudio\VC\Tools\Llvm\x64\bin'
REPO = r'F:\Any360\any360-cpuperf'


def symbolize(exe, rvas, image_base):
    out = {}
    rvas = sorted(set(rvas))
    for i in range(0, len(rvas), 4000):
        chunk = rvas[i:i + 4000]
        inp = '\n'.join(hex(image_base + r) for r in chunk) + '\n'
        res = subprocess.run([os.path.join(LLVM, 'llvm-symbolizer.exe'), '--obj=' + exe, '--functions=linkage',
                              '--no-inlines', '--output-style=GNU', '--demangle'],
                             input=inp, capture_output=True, text=True)
        lines = res.stdout.split('\n')
        for k, r in enumerate(chunk):
            out[r] = lines[2 * k].strip() if 2 * k < len(lines) else '??'
    return out


_EXPORTS = {}


def dll_symbol(module, rva):
    path = os.path.join(r'C:\Windows\System32', module)
    if module not in _EXPORTS:
        table = []
        if os.path.exists(path):
            res = subprocess.run([os.path.join(LLVM, 'llvm-readobj.exe'), '--coff-exports', path], capture_output=True, text=True)
            for name, r in re.findall(r'Name: (\S+)\s+RVA: 0x([0-9A-Fa-f]+)', res.stdout):
                table.append((int(r, 16), name))
        table.sort()
        _EXPORTS[module] = table
    table = _EXPORTS[module]
    i = bisect.bisect_right(table, (rva, '~')) - 1
    return table[i][1] if i >= 0 else None


def image_base_of(exe):
    res = subprocess.run([os.path.join(LLVM, 'llvm-readobj.exe'), '--file-headers', exe], capture_output=True, text=True)
    return int(re.search(r'ImageBase:\s*0x([0-9A-Fa-f]+)', res.stdout).group(1), 16)


WAIT_RE = re.compile(r'^(Zw|Nt)(Wait|Delay|Alert|SignalAndWait|Yield|RemoveIoCompletion|ReleaseKeyedEvent|WaitForKeyedEvent)'
                     r'|^RtlDelayExecution|^SwitchToThread|^Sleep|^WaitFor|^RtlSleep|^RtlpWaitOn|^RtlWaitOn|^RtlpWait')
GUEST_RE = re.compile(r'(?:__imp__)?(?:guest_[a-z0-9]+_)?sub_([0-9A-F]{8})')


class Placer:
    def __init__(self, title):
        self.ranges = []
        mp = os.path.join(REPO, 'titles', title, 'modules.json')
        if os.path.exists(mp):
            for m in json.load(open(mp))['modules']:
                self.ranges.append((int(m['start'], 16), int(m['end'], 16), m['name'], m['kind']))
        self.ranges.sort(key=lambda r: r[1] - r[0])  # narrowest first

    def guest(self, addr):
        for lo, hi, name, kind in self.ranges:
            if lo <= addr < hi:
                return name
        return 'game code'

    def kind(self, fn, module):
        """-> (share, detail)."""
        if module != 'exe':
            m = module.lower()
            if fn and re.match(r'^(Zw|Nt)(DelayExecution|YieldExecution)', fn):
                return '(c) spin waits', fn
            if fn and WAIT_RE.search(fn):
                return '(c) waits', fn
            if re.match(r'^(nv|amd|vulkan|ig|dxgi|d3d|atig|amdvlk)', m):
                return '(r) renderer + GPU driver', module
            if m.startswith('rexruntime'):
                return '(d) host', 'ReXGlue runtime (rexruntime.dll)'
            if m.startswith('sdl'):
                return '(d) host', 'SDL (audio, input)'
            return '(d) host', 'DLL ' + module
        if not fn or fn == '??':
            return '(d) host', 'exe, no symbol'
        g = GUEST_RE.fullmatch(fn.split('(')[0])
        if g:
            where = self.guest(int(g.group(1), 16))
            if 'D3D runtime' in where:
                return '(b1) D3D runtime', 'recompiled ' + where
            return '(a) title code', where
        if re.match(r'^(?:__imp__)?(?:guest_[a-z0-9]+_)?__(save|rest)(gpr|fpr|vmx)', fn):
            return '(a) title code', 'register save/restore helpers'
        if re.search(r'rex::ppc|simde|ppc_', fn):
            return '(a) title code', 'rex::ppc / simde helpers'
        if re.search(r'CommandProcessor|command_processor|ExecutePacket|ExecuteRecord|::Pm4|RingBuffer', fn):
            return '(b2) command processor', fn.split('(')[0][:80]
        if 'any360::gfx' in fn or 'Vulkan' in fn or re.search(r'\bvk[A-Z]|spv::|SpirvShader|ShaderTranslator', fn):
            return '(r) renderer + GPU driver', 'Any360 gfx/renderer'
        if re.search(r'any360::xdk|d3d|D3d|D3D', fn):
            return '(b1) D3D runtime', 'Any360 natives'
        if re.search(r'Scheduler::(Delay|ZeroDelay|Wait|Yield)|PreciseSleep|SpinPacer|WaitFor|Wait\b|::Wait', fn):
            return '(c) waits', 'Any360 sys wait code'
        if 'any360::sys' in fn or fn.startswith('any360_'):
            return '(d) host', 'Any360 sys'
        if 'any360::' in fn:
            return '(d) host', 'Any360 host binding'
        if 'rex::' in fn:
            return '(d) host', 'ReXGlue runtime (static)'
        return '(d) host', 'exe C++ (std, other)'


def main():
    d, title = sys.argv[1], sys.argv[2]
    tag = sys.argv[3] if len(sys.argv) > 3 else 'p'
    stem = os.path.join(d, f'{title}-{tag}')
    rows = open(stem + '.raw.csv', encoding='ascii').read().split('\n')
    head = rows[0]
    wall = float(re.search(r'wall_s ([\d.]+)', head).group(1))
    m = re.search(r'cpu_s ([\d.]+)', head)
    cpu_s = float(m.group(1)) if m else None
    exe = head.split(' exe ', 1)[1].strip()
    exe_base = int(re.search(r'exe_base 0x([0-9A-F]+)', head).group(1), 16)
    threads, samples, callers = {}, [], collections.defaultdict(dict)
    for r in csv.reader(x for x in rows[2:] if x):
        if r[0] == 'thread':
            threads[int(r[1])] = (r[2], int(r[3]))
        elif r[0] == 'sample':
            samples.append((int(r[1]), int(r[2], 16), int(r[3]), int(r[4], 16), r[5]))
        elif r[0] == 'caller':
            callers[int(r[1])][int(r[2], 16)] = int(r[3])
    ib = image_base_of(exe)
    exe_dir = os.path.dirname(exe)
    # The title's own DLLs (Split/Second's modules) are symbolized like the exe, from their PDBs beside them.
    title_dlls = {m for (_, _, _, _, m) in samples if m != 'exe' and os.path.exists(os.path.join(exe_dir, m))
                  and not m.lower().startswith('rex')}
    dll_names = {}
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import rexmap
    for mod in title_dlls:
        path = os.path.join(exe_dir, mod)
        rvas = [a - mb for (_, a, _, mb, m) in samples if m == mod]
        if os.path.exists(os.path.splitext(path)[0] + '.pdb'):
            dll_names[mod] = symbolize(path, rvas, image_base_of(path))
            continue
        table = rexmap.load(path)  # no PDB: the module's guest function table
        if not table:
            continue
        starts = [h for h, _ in table]
        dll_names[mod] = {}
        for r in set(rvas):
            i = bisect.bisect_right(starts, r) - 1
            dll_names[mod][r] = f'sub_{table[i][1]:08X}' if i >= 0 else '??'

    exe_rvas = [a - exe_base for (_, a, _, _, m) in samples if m == 'exe']
    exe_rvas += [a - exe_base for t in callers.values() for a in t]
    names = symbolize(exe, exe_rvas, ib)
    P = Placer(title)
    share = collections.Counter(); detail = collections.Counter(); by_fn = collections.Counter()
    by_tshare = collections.defaultdict(collections.Counter); by_thread = collections.Counter()
    wait_dll = collections.defaultdict(int)  # tid -> cycles in DLL waits (to attribute by caller)
    total = 0
    lib_fn = collections.Counter(); host_fn = collections.Counter()
    for tid, a, c, mb, mod in samples:
        if mod in dll_names:
            fn = dll_names[mod].get(a - mb); k, det = P.kind(fn, 'exe')
        else:
            fn = names.get(a - exe_base) if mod == 'exe' else dll_symbol(mod, a - mb)
            k, det = P.kind(fn, mod)
        if k == '(d) host':
            host_fn[(fn if (mod == 'exe' or mod in dll_names) else f'{mod}!{fn}') or '??'] += c
        share[k] += c; detail[(k, det)] += c; by_tshare[tid][k] += c; by_thread[tid] += c
        by_fn[fn if (mod == 'exe' or mod in dll_names) else f'{mod}!{fn}'] += c
        g = GUEST_RE.fullmatch((fn or '').split('(')[0])
        if g:
            where = P.guest(int(g.group(1), 16))
            if where != 'game code':
                lib_fn[(where, 'sub_' + g.group(1))] += c
        total += c
    # The functions that asked for the DLL time (waits included), per thread; caller cycles include all DLL time.
    asked = collections.Counter()
    for tid, t in callers.items():
        for a, c in t.items():
            asked[(names.get(a - exe_base) or '??')] += c
    thread_cycles = sum(v[1] for v in threads.values())
    ghz = thread_cycles / cpu_s / 1e9 if cpu_s else None
    procs = cpu_s / wall if cpu_s else None
    fr = frames_in_window(stem)
    fps = fr['fps'] if fr else None
    out = [f'{title} {tag}: {wall:.1f} s sampled, {len(samples)} addresses, exe {exe}']
    if procs:
        out.append(f'process: {procs:.2f} processors on average ({cpu_s:.1f} s of CPU), {ghz:.2f} G thread-cycles a CPU second')
    if fr:
        out.append(f'window: {fps:.1f} FPS average of {len(fr["lines"])} periods: ' + '; '.join(fr['lines']))
    out.append('')
    out.append('shares of the sampled cycles (ms a frame = CPU time a frame, all threads):')
    res = {'title': title, 'tag': tag, 'fps': fps, 'procs': procs, 'shares': {}, 'threads': []}
    for k, c in sorted(share.items()):
        ms = c / total * procs * 1000.0 / fps if (fps and procs) else None
        res['shares'][k] = {'pct': 100.0 * c / total, 'ms_frame': ms}
        out.append(f'  {100.0*c/total:5.1f}%  ' + (f'{ms:6.2f} ms/f  ' if ms is not None else '') + k)
        for (kk, det), cc in detail.most_common():
            if kk == k and cc / total >= 0.003:
                out.append(f'           {100.0*cc/total:5.1f}%  {det}')
    # The profiler puts the cycles a thread used since its last sample on where it is found: a thread found parked
    # carries the work it did before parking. Those cycles go back to the thread's other kinds, in their proportions.
    fixed = collections.Counter()
    for tid, ks in by_tshare.items():
        w = ks.get('(c) waits', 0); rest = sum(v for k, v in ks.items() if k != '(c) waits')
        for k, v in ks.items():
            if k != '(c) waits':
                fixed[k] += v + (w * v / rest if rest else 0)
        if not rest:
            fixed['(c) waits (thread never seen running)'] += w
    out.append('')
    out.append('shares with a parked thread\'s cycles given back to its own work (see the profiler note):')
    res['shares_redistributed'] = {}
    for k, c in sorted(fixed.items()):
        ms = c / total * procs * 1000.0 / fps if (fps and procs) else None
        res['shares_redistributed'][k] = {'pct': 100.0 * c / total, 'ms_frame': ms}
        out.append(f'  {100.0*c/total:5.1f}%  ' + (f'{ms:6.2f} ms/f  ' if ms is not None else '') + k)
    out.append('')
    out.append('threads, whole window (busy share of one core; busy ms a frame; what it runs):')
    for tid, (nm, cy) in sorted(threads.items(), key=lambda kv: -kv[1][1])[:14]:
        core = cy / (ghz * 1e9) / wall if ghz else 0
        ms = core * 1000.0 / fps if fps else 0
        ks = ', '.join(f'{k[:4]}{100.0*v/max(by_thread[tid],1):.0f}%' for k, v in by_tshare[tid].most_common(4))
        top = collections.Counter()
        out.append(f'  {core*100:5.1f}% {ms:6.2f} ms/f  t{tid} "{nm}"  [{ks}]')
        res['threads'].append({'tid': tid, 'name': nm, 'core': core, 'ms_frame': ms, 'kinds': {k: v / max(by_thread[tid], 1) for k, v in by_tshare[tid].items()}})
    out.append('')
    out.append('functions that asked for the DLL time (waits, driver calls), share of all sampled cycles:')
    for f, c in asked.most_common(15):
        out.append(f'  {100.0*c/total:5.1f}%  {f[:110]}')
    out.append('')
    out.append('top functions:')
    for f, c in by_fn.most_common(45):
        out.append(f'  {100.0*c/total:5.2f}%  {str(f)[:120]}')
    out.append('')
    out.append('(d) host, top functions (% of all sampled cycles):')
    for f, c in host_fn.most_common(30):
        out.append(f'  {100.0*c/total:5.2f}%  {str(f)[:120]}')
    out.append('')
    out.append('XDK library functions (modules.json ranges; % of all sampled cycles, CPU ms a frame):')
    res['library'] = []
    for (lib, f), c in lib_fn.most_common(30):
        ms = c / total * procs * 1000.0 / fps if (fps and procs) else None
        res['library'].append({'library': lib, 'function': f, 'pct': 100.0 * c / total, 'ms_frame': ms})
        out.append(f'  {100.0*c/total:5.2f}%  ' + (f'{ms:6.3f} ms/f  ' if ms is not None else '') + f'{f}  {lib}')
    text = '\n'.join(out)
    open(stem + '.breakdown.txt', 'w', encoding='utf-8').write(text + '\n')
    json.dump(res, open(stem + '.breakdown.json', 'w'), indent=1)
    print(text)


def frames_in_window(stem):
    try:
        win = open(stem + '.window.txt', encoding='ascii', errors='replace').read()
        log = open(stem + '.log', encoding='utf-8', errors='replace').read().split('\n')
    except OSError:
        return None
    m0 = re.search(r'profile from (\d+) s', win); m1 = re.search(r'profile to (\d+) s', win)
    t0 = re.search(r't0 (\d\d):(\d\d):(\d\d)\.(\d+)', win)
    if not (m0 and m1 and t0):
        return None
    start = int(t0.group(1)) * 3600 + int(t0.group(2)) * 60 + int(t0.group(3))
    lines, fps_list = [], []
    for l in log:
        m = re.match(r'\[\d+-\d+-\d+ (\d+):(\d+):(\d+)\.(\d+)\]', l)
        if not m:
            continue
        rel = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + int(m.group(3)) - start
        mm = re.search(r'Any360: ([\d.]+) FPS(; per frame: (\d+) draws| with the diagnostics off)', l)
        if mm and int(m0.group(1)) + 5 <= rel <= int(m1.group(1)) + 1:
            fps_list.append(float(mm.group(1)))
            bound = re.search(r'\(the ([^)]*) bound\)', l)
            cpu = re.search(r'CPU (\d+)% of a core', l); gpu = re.search(r'GPU (\d+)% \(system\)', l)
            s = f'{rel}s {mm.group(1)}'
            if mm.group(3): s += f' {mm.group(3)}dr'
            if bound: s += ' ' + bound.group(1).replace("the ", '').replace("'s thread", '')
            if cpu: s += f' cpu{cpu.group(1)}'
            if gpu: s += f' gpu{gpu.group(1)}'
            lines.append(s)
    if not fps_list:
        return None
    return {'fps': sum(fps_list) / len(fps_list), 'lines': lines}


if __name__ == '__main__':
    main()
