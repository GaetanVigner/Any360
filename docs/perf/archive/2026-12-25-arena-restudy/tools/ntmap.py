import re,subprocess,bisect,sys
O=sys.argv[1]; D='C:/Windows/System32/ntdll.dll'
ex=sorted((int(l.split()[0],16),l.split()[1]) for l in open('ntdll-exports.txt') if len(l.split())>1)
starts=[a for a,_ in ex]
def near(r):
    i=bisect.bisect_right(starts,r)-1; return '%s+%X'%(ex[i][1],r-ex[i][0])
base=None
# code functions from pdata
u=subprocess.run([O+'/llvm-objdump','-p',D],capture_output=True,text=True).stdout
m=re.search(r'ImageBase\s+([0-9a-fA-F]+)',u); base=int(m.group(1),16)
def fn(r,n=0x3000):
    t=subprocess.run([O+'/llvm-objdump','-d','--no-show-raw-insn','--start-address=0x%x'%(base+r),'--stop-address=0x%x'%(base+r+n),D],capture_output=True,text=True).stdout
    return t
def calls(r,n):
    s={}
    for x in re.findall(r'(?:call|jmp)q?\s+0x([0-9a-f]+)',fn(r,n)):
        t=int(x,16)-base
        if not r<=t<r+n: s[near(t)]=s.get(near(t),0)+1
    return s
for name in ('RtlSizeHeap','RtlFreeHeap','RtlAllocateHeap','RtlQueryPerformanceCounter'):
    r=dict((b,a) for a,b in ex)[name]; i=bisect.bisect_right(starts,r)
    print(name,hex(r),'next',ex[i],'size',hex(ex[i][0]-r))
r=dict((b,a) for a,b in ex)
print('RtlAllocateHeap calls',calls(r['RtlAllocateHeap'],0x180))
print('RtlFreeHeap calls',calls(r['RtlFreeHeap'],0x180))
print('---closure')
u=subprocess.run([O+'/llvm-readobj','--unwind',D],capture_output=True,text=True).stdout
rf=sorted((int(a,16)-(base if int(a,16)>base else 0),int(b,16)-(base if int(b,16)>base else 0)) for a,b in re.findall(r'StartAddress:.*?\(?(0x[0-9A-Fa-f]+)\)?\s+EndAddress:.*?\(?(0x[0-9A-Fa-f]+)\)?\s',u))
print(len(rf),'runtime functions')
st=[a for a,_ in rf]
def func(t):
    i=bisect.bisect_right(st,t)-1; return rf[i] if i>=0 and t<rf[i][1] else None
for root in('RtlAllocateHeap','RtlFreeHeap'):
    seen={}; q=[(r[root],0)]
    while q:
        a,d=q.pop(0); f=func(a) or (a,a+0x100)
        if f[0] in seen or d>3: continue
        seen[f[0]]=(d,f[1]-f[0])
        for x in re.findall(r'(?:callq?|jmpq?)\s+0x([0-9a-f]+)',fn(f[0],f[1]-f[0])):
            t=int(x,16)-base
            if not f[0]<=t<f[1]: q.append((t,d+1))
    print(root,[(near(k),d,hex(n)) for k,(d,n) in seen.items() if any(near(k).startswith(z) for z in('RtlSizeHeap','RtlFreeHeap','RtlAllocateHeap')) and d<3][:30])
print('functions in the RtlSizeHeap range',[(near(a),hex(b-a)) for a,b in rf if r['RtlSizeHeap']<=a<376208])
