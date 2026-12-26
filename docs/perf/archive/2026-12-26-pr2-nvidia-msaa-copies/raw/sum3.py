import re,random,statistics as st,sys
R='F:/Crackdown/scratch/fn-handler/pr2/'; tag=sys.argv[1]
raw=open(R+tag+'-runs.txt','rb').read(); runs=raw.decode('utf-16' if raw[:2]==b'\xff\xfe' else 'utf-8','replace')
bad={(m[1],m[2],int(m[3])) for m in re.finditer(r's(\d) (\w+) (\d+) exit .*DISTURBED',runs)}
print('runs',len(re.findall(r'exit 0',runs)),'disturbed',sorted(bad)); random.seed(1)
def perm(a,b,n=20000):
    al=a+b; r=sorted(al); K=[(r.index(v)+len(r)-1-r[::-1].index(v))/2 for v in al]; k=len(a); m=k*sum(K)/len(K)
    o=abs(sum(K[:k])-m); return (sum(abs(sum(random.sample(K,k))-m)>=o-1e-9 for _ in range(n))+1)/(n+1)
def boot(a,b,n=4000):
    x=sorted(100*(st.median(random.choices(b,k=len(b)))/st.median(random.choices(a,k=len(a)))-1) for _ in range(n)); return x[n//40],x[-n//40]
for s in '12':
    d={}
    for v in ('main','pr','control'):
        for i in range(1,13):
            if (s,v,i) in bad: continue
            t=open(R+('truemain/' if tag=='truemain' else 'truemain-rtx/')+f's{s}-{v}-{i}.log','rb').read().decode('utf-8','replace')
            f=lambda p:[float(x) for x in re.findall(p,t)][1:]
            d.setdefault(v,[]).append((st.mean(f(r'pass \d+: [\d.]+ ms running the kicks \(([\d.]+)')),st.mean(f(r'pass \d+: GPU ([\d.]+) ms a frame')),st.mean(f(r'by kind:.*?2x layer copies ([\d.]+)')),(re.search(r'every pass: (.*)',t) or [0,'none'])[1]))
    print('scale',s,{v:({x[3] for x in d[v]},len(d[v])) for v in d})
    for k,n in enumerate(('frame','GPU','layer')):
        a={v:[x[k] for x in d[v]] for v in d}
        print(f'  {n:5}',' | '.join(f'{v} {st.median(x):.3f} [{min(x):.3f}-{max(x):.3f}]' for v,x in a.items()))
        for p,q in (('main','pr'),('main','control'),('pr','control')):
            lo,hi=boot(a[p],a[q]); print(f'        {q} vs {p}: {100*(st.median(a[q])/st.median(a[p])-1):+.2f}% [{lo:+.1f},{hi:+.1f}] p {perm(a[p],a[q]):.4f}')
