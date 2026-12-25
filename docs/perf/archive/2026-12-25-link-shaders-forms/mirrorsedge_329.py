"""Replays the self-test's own generator for Mirror's Edge's case "shader link" (d3d_selftest.cpp, d3d_cases.h at
20f18942) and lists the calls whose part has its byte 8 at 7 in the low 3 bits and which the title's code links."""
import re,sys,time
import numpy as np
N,M=312,156
A=np.uint64(0xB5026F5AA96619E9); UM=np.uint64(0xFFFFFFFF80000000); LM=np.uint64(0x7FFFFFFF)
def seed(s):
    mt=[s&(2**64-1)]
    for i in range(1,N): mt.append((6364136223846793005*(mt[-1]^(mt[-1]>>62))+i)&(2**64-1))
    return np.array(mt,dtype=np.uint64)
one=np.uint64(1)
def twist(mt):
    def f(u,l,m):
        x=(u&UM)|(l&LM)
        return m^(x>>one)^((x&one)*A)
    mt[:M]=f(mt[:M],mt[1:M+1],mt[M:])
    mt[M:N-1]=f(mt[M:N-1],mt[M+1:N],mt[:M-1])
    mt[N-1:]=f(mt[N-1:],mt[:1],mt[M-1:M])
def temper(x):
    x=x^((x>>np.uint64(29))&np.uint64(0x5555555555555555))
    x=x^((x<<np.uint64(17))&np.uint64(0x71D67FFFEDA60000))
    x=x^((x<<np.uint64(37))&np.uint64(0xFFF7EEE000000000))
    return x^(x>>np.uint64(43))
class R:
    def __init__(s,sd): s.mt=seed(sd); s.p=N; s.o=None
    def __call__(s):
        if s.p>=N: twist(s.mt); s.o=temper(s.mt); s.p=0
        v=int(s.o[s.p]); s.p+=1; return v
    def block(s,n,keep):
        out=np.empty(keep,np.uint64); k=0
        while k<n:
            if s.p>=N:
                twist(s.mt); s.p=0
                s.o=temper(s.mt)
            t=min(N-s.p,n-k)
            if k<keep:
                e=min(keep,k+t); out[k:e]=s.o[s.p:s.p+e-k]
            s.p+=t;k+=t
        return out
r0=R(5489); 
for _ in range(9999): r0()
assert r0()==9981545732273789042
h=0xcbf29ce484222325
for c in b"shader link": h=((h^c)*0x100000001b3)&(2**64-1)
rng=R((0x5EED0000^(h&0xFFFFFFFF))&0xFFFFFFFF)
be=lambda b,o:int.from_bytes(b[o:o+4],'big')
u=lambda:rng()&0xFFFFFFFF
seven=[];diff=[];own_med=[]
t=time.time()
for call in range(3000):
    s=bytearray(rng.block(32768,0xA000//8).tobytes())
    def put(o,v): s[o:o+4]=(v&0xFFFFFFFF).to_bytes(4,'big')
    part,pixel,code,word=0x2000,0x5000,0x9000,0x7F00
    put(part+24,rng()%4); put(part+28,rng()%8)
    z=rng()%8==0
    b=7 if z else rng()%7
    put(part+8,(be(s,part+8)&0xF8FFFFFF)|b<<24)
    px=rng()%4!=0
    outs=rng()%9; words=be(s,part+28)+be(s,part+24)+9
    a=u(); f=rng()%16==0
    put(part+20,(a&~0x403E0)|outs<<5|(0x40000 if f else 0))
    sem=[];sm=rng()%3
    for i in range(outs):
        sem.append(sm)
        a=u(); reg=rng()%16
        put(part+4*(words+i),(a&0xF000F000)|(3*i)<<16|reg<<8|sm)
        n=1+rng()%3
        for k in range(n):
            a=u(); put(part+4*(words+outs+3*i+k),(a&0xFFFFE000)|(0x1000 if k+1==n else 0)|rng()%64)
        sm+=1+rng()%3
    if px:
        ins=0
        for i in range(outs):
            if rng()%2:
                a=u(); put(pixel+32+4*ins,(a&0xFFFFF000)|(rng()%16)<<8|sem[i]); ins+=1
        a=u(); last=rng()%16; f=rng()%16==0
        put(pixel+20,(a&~0x203FF)|ins<<5|last|(0x20000 if f else 0))
    # the title's code, sub_82816A00 with sub_82816878 / sub_82816948
    before=bytes(s)
    fl=be(s,part+20)
    if not fl&0x40000 and not(px and be(s,pixel+20)&0x20000):
        o=part+4*words; done=0; last=0; ins=0; ip=pixel+32
        if px:
            pf=be(s,pixel+20); last=pf&31; ins=(pf>>5)&31
            if last: last-=1
        def ex(o):
            at=part+4*(((be(s,o)>>16)&0xFFF)+outs+words)
            while True:
                w=be(s,at); yield code+12*(w&0xFFF)
                if w&0x1000: return
                at+=4
        def empty(o):
            for at in ex(o): put(at,0xC8000000);put(at+4,0);put(at+8,0x02000000)
        for i in range(ins):
            q=s[ip+3]
            while done<outs and s[o+3]<q: empty(o);done+=1;o+=4
            if (be(s,o)^be(s,ip))&0xF00:
                for at in ex(o): put(at,(be(s,at)&~0xF)|(be(s,ip)>>8)&0xF)
            o+=4;ip+=4;done+=1
        while done<outs: empty(o);done+=1;o+=4
        put(word,(be(s,word)&~0x00F00000)|(last<<20)&0x00F00000)
    ch=[i for i in range(len(s)) if s[i]!=before[i]] if s!=before else []
    own_med.append(len(ch)); 
    if z: seven.append(call)
    if z and ch: diff.append((call,ch[0]))
print('time',time.time()-t)
nat=sorted(0 if c in set(seven) else own_med[c] for c in range(3000))
print('calls with +8 low bits 7:',len(seven),'; of those the title links and changes memory:',len(diff))
print('median output: title',sorted(own_med)[1500],'native',nat[1500])
got=[(int(a),int(b,16)) for a,b in re.findall(r'call (\d+)(?:: memory)? at ([0-9A-F]{8})',next(l for l in open('F:/Crackdown/scratch/bind-ready-me/archive/d3d_selftest-1391.txt') if l.startswith('shader link')))]
mine=[(c,0x34087000+a) for c,a in diff[:len(got)]]
print('listed by the run ',[(c,hex(a)) for c,a in got]);print('predicted         ',[(c,hex(a)) for c,a in mine]); print('the same:',got==mine)
