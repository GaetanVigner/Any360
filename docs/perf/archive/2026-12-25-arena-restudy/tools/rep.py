import re
for t in 'city ssrace bowerstone drive coop elev lamp fc3'.split():
    v={}
    for n in (1,3):
        try: s=open(f'replay/{t}-rep{n}.txt',errors='replace').read()
        except: break
        m=re.search(r'host allocations (\d+) \(([\d.]+) MB',s); p=re.search(r'(\d+) presented',s); d=re.search(r': (\d+) draws, (\d+) skipped, (\d+) failed',s); u=re.search(r'(\d+) texture uploads',s); ms=re.findall(r'([\d.]+) ms a frame on the command processor.s thread, ([\d.]+) on the renderer.s, ([\d.]+) waiting',s); err=re.findall(r'LOST|error|failed to',s)[:2]
        if not m: print(t,n,'no line',s[-300:]); break
        v[n]=(int(m[1]),float(m[2]),int(p[1]),d.groups(),u[1],ms[-1:],err)
    if len(v)<2: continue
    f=(v[3][2]-v[1][2])/2; 
    print(t,'frames/pass',f,'allocs/frame %.0f MB/frame %.1f'%((v[3][0]-v[1][0])/2/f,(v[3][1]-v[1][1])/2/f),'draws',v[1][3],'last-pass ms',v[3][5],'uploads run1/run3',v[1][4],v[3][4],v[3][6]) if f else print(t,v)
