import re,statistics as st,sys
P=re.compile(r'^\[\S+ (\d+):(\d+):([\d.]+)\].*Any360: ([\d.]+) FPS with the diag.*?median ([\d.]+) ms.*?10% low ([\d.]+) FPS, 1% low ([\d.]+) FPS.*?slowest frame ([\d.]+) ms, (\d+) over 16.7 ms(?:, (\d+) over 50)?.*?(\d+) MB private.*?CPU (\d+)% of a core.*?GPU (\d+)%')
S=re.compile(r'^\[\S+ (\d+):(\d+):([\d.]+)\]')
def med(v): return round(st.median(v),1)
for f in sys.argv[1:]:
    L=open(f+'.log',encoding='utf-8',errors='replace').read().split('\n')
    t0=None;R=[]
    for l in L:
        m=S.match(l)
        if not m: continue
        t=int(m[1])*3600+int(m[2])*60+float(m[3])
        if t0 is None: t0=t
        p=P.match(l)
        if p and t-t0>=145: R.append([float(x or 0) for x in p.groups()[3:]])
    c=list(zip(*R))
    print(f"{f}: {len(R)} race periods; FPS {med(c[0])}, median frame {med(c[1])} ms, 10% low {med(c[2])}, 1% low {med(c[3])}, slowest {max(c[4])} ms, frames over 50 ms a period {med(c[6])}, private {med(c[7])} MB, CPU {med(c[8])}% of a core, GPU {med(c[9])}%")
