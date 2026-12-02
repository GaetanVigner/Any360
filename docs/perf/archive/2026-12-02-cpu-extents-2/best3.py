import sys,re,math
d=sys.argv[1]
for kind in sys.argv[2:]:
    best={}; base=[]
    for r in (1,2,3):
        txt=open(f'{d}/{kind}_bench_run{r}.txt',encoding='utf-8-sig',errors='replace').read()
        for l in txt.splitlines():
            m=re.match(r'\s+(sub_\w+)\s+(\d+) \|\s+([\d.]+)\s+([\d.]+) \|',l)
            if m:
                o=best.get(m.group(1),(1e18,1e18)); best[m.group(1)]=(min(o[0],float(m.group(3))),min(o[1],float(m.group(4))))
            if 'baseline' in l: base.append(l.split(':')[-1].strip())
    a=sum(v[0] for v in best.values()); b=sum(v[1] for v in best.values())
    g=math.exp(sum(math.log(v[1]/v[0]) for v in best.values())/len(best))
    lo=sum(1 for v in best.values() if v[1]/v[0]<0.95); hi=sum(1 for v in best.values() if v[1]/v[0]>1.05)
    print(kind, len(best), f'{a:,.1f} {b:,.1f} {b/a:.3f}x geo {g:.3f}x <0.95 {lo} >1.05 {hi}', base)
