import os,re,sys,statistics as st
d=sys.argv[1]; r={}
for f in sorted(os.listdir(d)):
    m=re.match(r'(\w+)-([AB])-(\w+)-(\d+)\.txt',f)
    if not m: continue
    c,l,v,i=m.groups(); raw=open(os.path.join(d,f),'rb').read(); t=raw.decode('utf-16') if raw[:2] in (b'\xff\xfe',b'\xfe\xff') else raw.decode('utf-8','replace')
    g=re.search(r'pass 2: GPU ([0-9.]+) ms',t); k=re.search(r'pass 2: GPU ms a frame by kind: (.*)',t); run=re.search(r'pass 2: ([0-9.]+) ms running the kicks',t)
    if not g: print('missing',f); continue
    kinds=dict((a.strip(),float(b)) for a,b in re.findall(r'([a-zA-Z0-9 -]+?) ([0-9.]+)',k.group(1)))
    ex=re.search(r'exit|fail|error',t[-300:],re.I)
    r.setdefault((c,l,v),[]).append(dict(gpu=float(g.group(1)),run=float(run.group(1)),memx=kinds.get('memexports',0),other=kinds.get('other',0),draws=kinds.get('draws',0)))
print('cap lane var n gpu_ms run_ms memx other draws (pass 2 totals, medians)')
for key,rs in sorted(r.items()):
    print(*key,len(rs),*(f"{st.median(x[k] for x in rs):.2f}" for k in ['gpu','run','memx','other','draws']))

