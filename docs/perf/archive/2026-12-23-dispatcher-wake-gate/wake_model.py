"""Item 20: a frame's threads on N processors, the dispatcher's wake sent under its lock (main) or after it.

What is modelled, from docs/perf/archive/2026-12-02-dispatcher-wake (measured there):
- a wake onto an idle processor takes 4.6 us, whichever way it is sent;
- with none idle, the host's priority boost lets the woken thread preempt an unboosted one. After the lock it runs
  0.8 us later and goes on. Under the lock it finds the lock held and sleeps again (6.4 us for the round trip), then
  `after_block`: 'queued' waits for a processor without a boost, 'preempts' takes one again;
- a boost lasts until the thread has run a quantum or waits again.
Workloads: a title thread that spreads jobs over three workers and hands a frame to a render thread one frame behind,
which feeds a command processor in batches; an audio thread every 5 ms. The same work per frame for every form.
"""
import heapq, random, sys, statistics as st
QUANTUM = 15000.0
class T:
    def __init__(s, name): s.name=name; s.left=0.0; s.boost=0.0; s.core=None; s.ver=0; s.gen=None; s.began=0.0
class Sim:
    def __init__(s, cores, form, after_block, seed):
        s.t=0.0; s.q=[]; s.n=0; s.cores=[None]*cores; s.ready=[]; s.form=form; s.ab=after_block
        s.count={}; s.waits={}; s.rng=random.Random(seed*31+7); s.wakes=s.busy=0
    def at(s, dt, fn): s.n+=1; heapq.heappush(s.q,(s.t+dt,s.n,fn))
    def charge(s, th):
        ran=max(0.0,s.t-th.began); th.left=max(0.0,th.left-ran); th.boost=max(0.0,th.boost-ran); th.began=max(th.began,s.t)
    def start(s, th, c, cost):
        s.cores[c]=th; th.core=c; th.began=s.t+cost; th.ver+=1; v=th.ver
        s.at(cost+th.left, lambda: th.ver==v and s.step(th))
    def off(s, th):
        c=th.core; th.core=None; th.ver+=1; s.cores[c]=None; return c
    def fill(s, c):
        if s.ready and s.cores[c] is None: s.start(s.ready.pop(0),c,0.8)
    def place(s, th, boosted, extra=0.0):
        if None in s.cores: return s.start(th,s.cores.index(None),4.6+extra)
        if boosted:
            for x in s.cores: s.charge(x)
            low=[i for i,x in enumerate(s.cores) if x.boost<=0]
            if low:
                c=s.rng.choice(low); old=s.off(s.cores[c]) if False else s.cores[c]; s.off(old)
                s.ready.insert(0,old); th.boost=QUANTUM; return s.start(th,c,0.8+extra)
        s.ready.append(th)
    def wake(s, th):
        s.wakes+=1
        if None in s.cores: th.boost=QUANTUM; return s.place(th,True)
        s.busy+=1
        if s.form=='after': return s.place(th,True)
        # Under the lock: the round trip costs a running thread its time, then the waiter is ready again.
        for x in s.cores: s.charge(x)
        low=[x for x in s.cores if x.boost<=0]
        if low:
            x=s.rng.choice(low); c=x.core; s.off(x); s.start(x,c,5.6)
        if s.ab=='preempts': s.place(th,True)
        else: th.boost=0.0; s.place(th,False)
    def set(s, ev):
        w=s.waits.get(ev)
        if w: s.wake(w.pop(0))
        else: s.count[ev]=s.count.get(ev,0)+1
    def step(s, th):
        s.charge(th)
        while True:
            op=next(th.gen,None)
            if op is None: return s.fill(s.off(th))
            k,a=op
            if k=='run':
                th.left=a; th.began=s.t; th.ver+=1; v=th.ver
                return s.at(a, lambda: th.ver==v and s.step(th))
            if k=='set':
                s.set(a)
                if th.core is None:   # the woken thread took this processor
                    th.left=0.0; return
                if th.began>s.t:      # it paid for the round trip
                    return
            else:
                if s.count.get(a,0): s.count[a]-=1; continue
                s.waits.setdefault(a,[]).append(th); return s.fill(s.off(th))
    def timer(s, ev, every, until):
        def f():
            s.set(ev)
            if until(): s.at(every,f)
        s.at(every,f)
def run(cores, form, ab, seed, scale, frames):
    s=Sim(cores,form,ab,seed); r=random.Random(seed); ends=[]
    slow=[1.6 if r.random()<.02 else 1.0 for _ in range(frames)]
    j=lambda m,f: m*scale*slow[f]*r.uniform(.75,1.25)
    work=[dict(a=j(900,f),b=j(250,f),c=j(250,f),w=[j(450,f) for _ in range(3)],r=[j(550,f) for _ in range(4)],g=[j(220,f) for _ in range(4)]) for f in range(frames)]
    def title():
        for f in range(frames):
            yield 'run',work[f]['a']
            for i in range(3): yield 'set','job%d'%i
            yield 'run',work[f]['b']
            for i in range(3): yield 'wait','done'
            yield 'run',work[f]['c']
            yield 'set','cmds'
            yield 'wait','room'
    def worker(i):
        for f in range(frames): yield 'wait','job%d'%i; yield 'run',work[f]['w'][i]; yield 'set','done'
    def render():
        for f in range(frames):
            yield 'wait','cmds'
            for k in range(4): yield 'run',work[f]['r'][k]; yield 'set','gpu'
            ends.append(s.t); yield 'set','room'
    def gpu():
        for f in range(frames):
            for k in range(4): yield 'wait','gpu'; yield 'run',work[f]['g'][k]
    def audio():
        while len(ends)<frames: yield 'wait','audio'; yield 'run',200.0
    s.count['room']=1
    for name,g in [('title',title()),('render',render()),('gpu',gpu()),('audio',audio())]+[('w%d'%i,worker(i)) for i in range(3)]:
        th=T(name); th.gen=g; s.ready.append(th)
    s.timer('audio',5000.0,lambda: len(ends)<frames)
    for c in range(cores): s.fill(c)
    while s.q and len(ends)<frames:
        s.t,_,fn=heapq.heappop(s.q); fn()
    assert len(ends)==frames,(len(ends),cores,form,ab)
    return [b-a for a,b in zip(ends[20:],ends[21:])], s.busy/max(1,s.wakes)
def low(x,p): x=sorted(x,reverse=True); n=max(1,int(len(x)*p)); return 1e6/st.mean(x[:n])
def main():
    seeds=int(sys.argv[1]) if len(sys.argv)>1 else 6
    print('late: share of the frames longer than main\'s 99th percentile (main: 1.00 by definition)')
    print('%-7s %-4s %-9s %-7s %8s %8s %8s %7s %9s'%('frames','cpus','relock','form','FPS','10% low','1% low','late%','no idle%'))
    for label,scale in (('3 ms',1.0),('40 ms',12.0)):
        for cores in (2,3,4,6,8):
            for ab in ('queued','preempts'):
                base=None
                for form in ('main','after'):
                    x=[]; b=[]
                    for sd in range(1,seeds+1):
                        d,f=run(cores,form,ab,sd,scale,1200 if scale==1 else 500); x+=d; b.append(f)
                    if base is None: base=sorted(x)[int(len(x)*.99)]; ref=(1e6/st.mean(x),low(x,.1),low(x,.01))
                    v=(1e6/st.mean(x),low(x,.1),low(x,.01))
                    print('%-7s %-4d %-9s %-7s %8.1f %8.1f %8.1f %7.2f %9.1f   %+5.1f%% %+5.1f%% %+5.1f%%'%(label,cores,ab,form,*v,100*sum(d>base for d in x)/len(x),100*st.mean(b),*[100*(p/q-1) for p,q in zip(v,ref)]))
main()
