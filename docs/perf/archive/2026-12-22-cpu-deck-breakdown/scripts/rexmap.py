"""Host function start -> guest address, from a ReXGlue module's PPCFuncMappings table ({u32 guest, u64 host VA})."""
import struct, sys, bisect, re, subprocess, os
LLVM = r'F:\VisualStudio\VC\Tools\Llvm\x64\bin'

def load(path):
    data = open(path, 'rb').read()
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    nsec = struct.unpack_from('<H', data, pe + 6)[0]; opt = struct.unpack_from('<H', data, pe + 20)[0]
    image_base = struct.unpack_from('<Q', data, pe + 24 + 24)[0]
    secs = []
    for i in range(nsec):
        o = pe + 24 + opt + 40 * i
        name = data[o:o + 8].rstrip(b'\0').decode(); vsize, va, rsize, raw = struct.unpack_from('<IIII', data, o + 8)
        secs.append((name, va, vsize, raw, rsize))
    text = [s for s in secs if s[0] == '.text'][0]
    lo, hi = image_base + text[1], image_base + text[1] + text[2]
    best = []
    for name, va, vsize, raw, rsize in secs:
        if name not in ('.data', '.rdata'): continue
        blob = data[raw:raw + rsize]
        i = 0
        n = len(blob) - 32
        while i < n:
            g, pad, h = struct.unpack_from('<IIQ', blob, i)
            if pad == 0 and lo <= h < hi and 0x80000000 <= g and i + 16 <= n:
                g2, pad2, h2 = struct.unpack_from('<IIQ', blob, i + 16)
                if pad2 == 0 and lo <= h2 < hi and g2 > g:
                    run = []
                    j = i
                    while j + 16 <= len(blob):
                        g3, p3, h3 = struct.unpack_from('<IIQ', blob, j)
                        if p3 != 0 or not (lo <= h3 < hi): break
                        run.append((h3 - image_base, g3)); j += 16
                    if len(run) > len(best): best = run
                    i = j; continue
            i += 8
    best.sort()
    return best

if __name__ == '__main__':
    m = load(sys.argv[1]); print(len(m), 'functions', hex(m[0][1]), hex(m[-1][1]))
