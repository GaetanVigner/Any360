# Waits that slept a frame (each registers a waiter: list nodes), from the wait log lines and the FPS lines of the same period.
import re,glob,datetime as dt
S='F:/Crackdown/scratch/'
L=[('fable2',S+'port-fable-2/prof-play.log'),('gta4',S+'port-gta-4/timed/RTX_010220.log'),('sonic06',S+'port-sonic/perfw-1391-2/log.txt'),('crackdown',S+'bind-ready-crackdown/ab1324-target-G/on-6-crackdown_085.log'),('mirrorsedge','F:/Mirrorsedge/MirrorsEdgeRewrite/out/build-ready-ab/logs/mirrorsedge_004.log'),('codbo','F:/COD BO/CoDBoRewrite/out/build-ready-after/logs/codbo_014.log'),('svr2009','F:/WWE SmackDown vs. Raw 2009/SvR2009Rewrite/out/build-1204/logs/svr2009_001.log'),('splitsecond','F:/Split-Second/SplitSecondRewrite/out/build-1324/logs/splitsecond_001.log'),('nfsmw',S+'port-nfs-mw/ab-hs/2-base.log'),('forza2','F:/Forza2/Forza2Rewrite/out/build/logs/forza2_060.log'),('burnoutparadise','F:/BurnoutParadise/BurnoutParadiseRewrite/out/build/logs/burnoutparadise_045.log'),('tdu',S+'bind-ready-tdu/verify-1391.log'),('simpsons','F:/The simpsons/recomp-refresh/simpsons/out/build-fsr/logs/simpsons_036.log')]
for t,p in L:
    w=[];f=[]
    try: fh=open(p,encoding='utf-8',errors='replace')
    except OSError as e: print(t,e); continue
    for l in fh:
        m=re.match(r'^\[(\S+ [\d:]+)',l)
        if not m: continue
        T=dt.datetime.fromisoformat(m[1])
        a=re.search(r'waits in (\d+) s: (\d+) taken at once, (\d+) slept',l)
        if a: w.append((T,int(a[3])/int(a[1]),int(a[2])/int(a[1])))
        b=re.search(r"Any360:(?: the runtime's GPU:)? ([\d.]+) FPS",l)
        if b: f.append((T,float(b[1])))
    if not w or not f: print(t,'wait lines',len(w),'fps lines',len(f)); continue
    w=w[len(w)//2:]; t0=w[0][0]; g=[x for T,x in f if T>=t0-dt.timedelta(seconds=10)] ; fps=sum(g)/len(g)
    s=sum(x[1] for x in w)/len(w); i=sum(x[2] for x in w)/len(w)
    print('%-12s fps %.1f slept/s %.0f = %.1f a frame; taken at once/s %.0f (%d lines)'%(t,fps,s,s/fps,i,len(w)))
