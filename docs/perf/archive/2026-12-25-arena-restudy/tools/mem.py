# Private memory over a run, per title: the newest long logs of each title, streamed (the "N MB private" of the frame reports).
import glob,os,re,datetime as dt
S='F:/Crackdown/scratch/'
G={'crackdown':[S+'bind-ready-crackdown/ab1324-tile/*.log',S+'bind-ready-crackdown/prof1324/*.log',S+'bind-ready-crackdown/ab1324-target-*/*.log',S+'bind-ready-crackdown/bench2/*.log'],
'mirrorsedge':['F:/Mirrorsedge/MirrorsEdgeRewrite/out/build-ready-a*/logs/*.log','F:/Mirrorsedge/MirrorsEdgeRewrite/out/build/logs/*.log'],
'codbo':['F:/COD BO/CoDBoRewrite/out/build-*/logs/*.log'],'svr2009':[S+'bind-ready-svr2009/verify-logs/*.log','F:/WWE SmackDown vs. Raw 2009/SvR2009Rewrite/out/*/logs/*.log'],
'simpsons':['F:/The simpsons/recomp-sys/out/*/logs/*.log','F:/The simpsons/recomp-refresh/simpsons/out/*/logs/*.log',S+'bind-ready-simpsons/*.log'],
'tdu':['F:/TDU/TDURewrite/out/build*/logs/*.log',S+'bind-ready-tdu/*.log'],
'splitsecond':['F:/Split-Second/SplitSecondRewrite/out/build*/logs/*.log'],
'fable2':[S+'port-fable-2/prof-*.log',S+'port-fable-2/*.log'],
'gta4':[S+'port-gta-4/timed/*.log','F:/GTA4/GTA4Rewrite/out/build-1391/logs/*.log'],
'sonic06':[S+'port-sonic/perfw-*/log.txt',S+'port-sonic/perf*/log.txt'],
'nfsmw':[S+'port-nfs-mw/ab-hs/*.log','F:/NFSMW/NFSMostWantedRewrite/out/build/logs/*.log'],
'forza2':['F:/Forza2/Forza2Rewrite/out/build*/logs/*.log'],'farcry3':['F:/FarCry3/FarCry3Rewrite/out/build*/logs/*.log'],
'burnoutparadise':['F:/BurnoutParadise/BurnoutParadiseRewrite/out/build*/logs/*.log']}
TS=re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)'); MB=re.compile(r'([\d.]+) MB private'); F=re.compile(r'([\d.]+) FPS'); V=re.compile(r'Any360[^\n]{0,40}?(\d+\.\d+\.\d{2,})'); W=re.compile(r'(\d+)x(\d+)')
def scan(p):
    r=[];ver=dev=None
    for l in open(p,encoding='utf-8',errors='replace'):
        if ver is None:
            m=V.search(l); ver=m and m.group(1)
        if dev is None and 'Vulkan device' in l: dev=l.split('Vulkan device')[1].strip()[:28]
        if 'MB private' in l and 'FPS' in l:
            t=TS.search(l);m=MB.search(l);f=F.search(l)
            if t and m and f: r.append((dt.datetime.fromisoformat(t.group(1)),float(m.group(1)),float(f.group(1))))
    return ver,dev,r
for t,gs in G.items():
    fs=sorted({f for g in gs for f in glob.glob(g) if os.path.getsize(f)<20e6},key=os.path.getmtime)[-14:]
    rows=[]
    for f in fs:
        v,d,r=scan(f)
        if len(r)<4: continue
        rows.append((( r[-1][0]-r[0][0]).total_seconds(),f,v,d,r))
    rows.sort(key=lambda x:-x[0])
    for dur,f,v,d,r in rows[:3]:
        t0=r[0][0]; n=len(r); half=r[n//2:]; q=lambda x:r[min(n-1,int(x*n))][1]
        xs=[(a-t0).total_seconds()/60 for a,_,_ in half]; ys=[b for _,b,_ in half]; mx=sum(xs)/len(xs); my=sum(ys)/len(ys)
        den=sum((x-mx)**2 for x in xs); sl=sum((x-mx)*(y-my) for x,y in zip(xs,ys))/den if den else 0
        print('%-11s %4.0fs v%s %s first %.0f 25%% %.0f 50%% %.0f 75%% %.0f last %.0f max %.0f; 2nd half slope %+.0f MB/min; FPS last %.0f | %s'%(t,dur,v,d,r[0][1],q(.25),q(.5),q(.75),r[-1][1],max(b for _,b,_ in r),sl,r[-1][2],f.replace('F:/','')))
    if not rows: print(t,'no log with the line in',len(fs),'files')
