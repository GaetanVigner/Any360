import subprocess,re,collections
for v in ('old','new'):
    c=collections.Counter(); sl=[]; lt=[]
    for s in range(1,121):
        o=subprocess.run([f'./t-{v}.exe',str(s*7919)],capture_output=True,text=True).stdout
        for l in o.split('\n'):
            m=re.match(r'FAIL line (\d+)',l)
            if m: c[int(m[1])]+=1
            m=re.search(r'3 ms overshoots: (\d+) spikes, (\d+) of 380.* (\d+)% slept',l)
            if m: sl.append(int(m[3])); lt.append((int(m[2]),int(m[1])))
    sl.sort(); print(v,'failing lines over 120 draws',dict(c),'| 3 ms overshoots: slept median',sl[60],'min',sl[0],'below 50%:',sum(x<=50 for x in sl),'late',sum(a for a,b in lt),'of',sum(b for a,b in lt),'spikes')
