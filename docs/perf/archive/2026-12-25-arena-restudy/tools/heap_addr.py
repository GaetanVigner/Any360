# The XDK heap entries of each title: callees of its known malloc/free/realloc in the generated code, their
# instruction sequence compared with Crackdown's RtlAllocateHeap / RtlFreeHeap / RtlReAllocateHeap.
import json,re,glob,difflib,sys
T={'crackdown':('F:/Crackdown/crackdown-xbox360-recompiled',{'malloc':'82ABB658','free':'82AB81A0','realloc':'82AC18F8'}),
'fable2':('F:/Fable2/Fable2Rewrite',{'malloc':'82CA3C68','free':'82CA5DC0','realloc':'82CA8570'}),
'forza2':('F:/Forza2/Forza2Rewrite',{'malloc':'82417720'}),
'gta4':('F:/GTA4/GTA4Rewrite',{'malloc':'82993298'}),
'mirrorsedge':('F:/Mirrorsedge/MirrorsEdgeRewrite',{'malloc':'829E3D90','free':'829E3E58','realloc':'829EDE38'}),
'svr2009':('F:/WWE SmackDown vs. Raw 2009/SvR2009Rewrite',{'malloc':'8258D850','free':'8257E650','realloc':'82586B10'}),
'farcry3':('F:/FarCry3/FarCry3Rewrite',{'malloc':'83611DC8','free':'83611D28'})}
def load(root):
    d=root+'/generated/default/'; a=json.load(open(d+'codegen.partition.json'))['assignments']
    return d,a
def body(d,a,x):
    if x not in a: return None
    n=a[x]
    for f in glob.glob(d+'*_recomp.%d.cpp'%n):
        s=open(f,encoding='utf-8',errors='replace').read()
        m=re.search(r'^DEFINE_REX_FUNC\(sub_%s\) \{'%x,s,re.M)
        if m: return s[m.start():s.find('\n}',m.start())]
def mn(b): return [l.strip()[3:].split()[0] for l in b.splitlines() if re.match(r'\s*// [a-z]',l)]
def callees(b):
    o=[]
    for c in re.findall(r'\b(?:sub_([0-9A-F]{8})|(__imp__\w+))\(ctx, base\)',b):
        c=c[0] or c[1]
        if c not in o: o.append(c)
    return o
d,a=load(T['crackdown'][0]); REF={k:mn(body(d,a,v)) for k,v in dict(HeapAlloc='82749258',HeapFree='82749B40',HeapReAlloc='82749E28',HeapSize='827484F0').items()}
print({k:len(v) for k,v in REF.items()}); out={}
for t,(root,fs) in T.items():
    d,a=load(root); seen={}
    for n,x in fs.items():
        b=body(d,a,x); cs=callees(b) if b else None; print(t,n,x,cs)
        for c in cs or []:
            if c.startswith('__') or c in seen: continue
            cb=body(d,a,c); 
            if not cb: continue
            m=mn(cb); r={k:round(difflib.SequenceMatcher(None,m,v,autojunk=False).ratio(),2) for k,v in REF.items()}
            k=max(r,key=r.get); seen[c]=k
            if r[k]>.5 and len(m)>20: print('   ',c,len(m),k,r[k],callees(cb)[:14]); out.setdefault(t,{})[k]=c
print(json.dumps(out,indent=1)); json.dump(out,open('heap_addr.json','w'))
