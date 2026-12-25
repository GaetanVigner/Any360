# Per profile: host heap leaves, the title's heap functions (range around HeapAlloc..HeapReAlloc), the lock under them, frames in the window.
import csv,re,json,datetime as dt,os,sys
S='F:/Crackdown/scratch/'
R={'crackdown':[(0x82747A00,0x8274A800)],'simpsons':[(0x82435900,0x82439400)],'tdu':[(0x82697D00,0x8269B700)],
'fable2':[(0x82238700,0x82239850),(0x82CBE800,0x82CC0500)],'forza2':[(0x8240EA00,0x82411900)],'gta4':[(0x829A4B00,0x829A7A00)],
'mirrorsedge':[(0x829FD900,0x82A00900)],'svr2009':[(0x8224F000,0x82251DA0)],'farcry3':[(0x82343E00,0x82346BF0)]}
C={'crackdown':['82ABB658','82AB81A0','82AC18F8'],'fable2':['82CA3C68','82CA5DC0','82CA8570','82CAAD40','82CAAE18'],'forza2':['82417720'],'gta4':['82993298'],'mirrorsedge':['829E3D90','829E3E58','829EDE38','829ED3E8'],'svr2009':['8258D850','8257E650','82586B10','82586D20','82586DF8']}
P=[('fable2','0.1.1413 RTX',S+'port-fable-2/prof-play-profile',S+'port-fable-2/prof-play.log'),
('fable2','0.1.1325 unc',S+'port-fable-2/prof-unc-profile',S+'port-fable-2/prof-unc.log'),
('gta4','RTX',S+'port-gta-4/timed/RTX-profile',S+'port-gta-4/timed/RTX_000454.log'),('gta4','RTX',S+'port-gta-4/timed/RTX-profile',S+'port-gta-4/timed/RTX_010220.log'),
('gta4','Radeon',S+'port-gta-4/timed/Radeon-profile',S+'port-gta-4/timed/Radeon_010734.log'),
('sonic06','1391',S+'port-sonic/perfw-1391-2/profile',S+'port-sonic/perfw-1391-2/log.txt'),
('crackdown','prof1324 noreverb',S+'bind-ready-crackdown/prof1324/profile-noreverb-p2',S+'bind-ready-crackdown/prof1324/noreverb-p2-crackdown_018.log'),
('crackdown','prof1324 skipexp',S+'bind-ready-crackdown/prof1324/profile-skipexp-p2',S+'bind-ready-crackdown/prof1324/skipexp-p2-crackdown_019.log'),
('mirrorsedge','bench2',S+'bind-ready-me/bench2/profile-after','F:/Mirrorsedge/MirrorsEdgeRewrite/out/build-ready-ab/logs/mirrorsedge_014.log'),
('codbo','after','F:/COD BO/CoDBoRewrite/out/build-ready-after/logs/profile',None),
('svr2009','verify',S+'bind-ready-svr2009/verify-logs/profile',S+'bind-ready-svr2009/verify-logs/verify.log')]
HEAP=('RtlSizeHeap','RtlFreeHeap','RtlAllocateHeap','RtlReAllocateHeap','malloc','free','malloc_base','free_base','realloc','realloc_base','calloc','calloc_base','operator new','operator delete','operator new[]','operator delete[]','aligned_malloc','aligned_free','_aligned_malloc','_aligned_free')
def frames(log,secs):
    import glob
    st=None;n=0;last=None;end=None;dev=ver=None;w=0;act=0
    for l in open(log,encoding='utf-8',errors='replace'):
        t=re.match(r'^\[(\S+ [\d:]+\.?\d*)',l)
        if 'Vulkan device' in l: dev=l.split('Vulkan device')[1].strip()[:26]
        if 'profiling the threads' in l and t: st=dt.datetime.fromisoformat(t.group(1))
        if ' profile of ' in l and t: end=dt.datetime.fromisoformat(t.group(1))
        m=re.search(r'Any360:(?: the runtime\'s GPU:)? ([\d.]+) FPS',l)
        if m and t:
            now=dt.datetime.fromisoformat(t.group(1))
            if st and last and not end and last>=st:
                d=(now-last).total_seconds(); n+=float(m.group(1))*d; act+=d
            last=now
    return dev,(n/act if act else None),act,st
for t,what,p,log in P:
    if not os.path.exists(p+'.csv'): print(t,what,'NO CSV',p); continue
    head=open(p+'.txt',encoding='utf-8',errors='replace').readline(); secs=float(re.search(r'Profile: ([\d.]+) s',head).group(1)); cpu=float(re.search(r'samples, (\d+) ms of proc',head).group(1)); tit=float(re.search(r'(\d+) ms of it under',head).group(1))
    if log is None:
        import glob
        c=[f for f in glob.glob(os.path.dirname(p)+'/*.log') if abs(os.path.getmtime(f)-os.path.getmtime(p+'.csv'))<900]
        log=min(c,key=lambda f:abs(os.path.getmtime(f)-os.path.getmtime(p+'.csv'))) if c else None
    dev,fps,act,st=frames(log,secs) if log and os.path.exists(log) else (None,None,0,None)
    hh={};guest={};lock={};edges={};crt={}
    rng=R.get(t,[]); inr=lambda a:any(x<=a<y for x,y in rng)
    for r in csv.reader(open(p+'.csv',encoding='utf-8',errors='replace')):
        if len(r)<4: continue
        if r[0]=='host' and r[2] in HEAP: hh[r[2]]=hh.get(r[2],0)+float(r[3])
        if r[0]=='title':
            a=int(r[1],16)
            if inr(a): guest[r[1]]=(float(r[3]),float(r[4]))
            if r[1] in C.get(t,[]): crt[r[1]]=(float(r[3]),float(r[4]))
        if r[0]=='called' and inr(int(r[1],16)): lock[r[2][:40]]=lock.get(r[2][:40],0)+float(r[3])
        if r[0]=='edge' and inr(int(r[1],16)) and (len(r[2])!=8 or not inr(int(r[2],16))): edges[r[2]+'>'+r[1]]=float(r[4])
    h=sum(hh.values()); g=sum(a for a,_ in guest.values())
    f=lambda x:'%.4f ms/frame'%(x/secs/fps) if fps else '? /frame'
    print('== %s [%s] %s log=%s start=%s fps=%s over %.0fs; %.0fs, cpu %.0f ms title %.0f'%(t,what,dev,log and log.split('/')[-1],st,fps and round(fps,1),act,secs,cpu,tit))
    print('   HOST heap %.0f ms = %.2f%% cpu = %.2f ms/s = %s : %s'%(h,100*h/cpu,h/secs,f(h),{k:round(v) for k,v in sorted(hh.items(),key=lambda x:-x[1])}))
    print('   GUEST heap own %.1f ms = %.3f%% cpu = %.3f ms/s = %s lock/called %s entry edges %s crt %s'%(g,100*g/cpu,g/secs,f(g),{k:round(v,1) for k,v in lock.items()},{k:round(v,1) for k,v in sorted(edges.items(),key=lambda x:-x[1])[:8]},crt) if rng else '   GUEST heap addresses not identified')
