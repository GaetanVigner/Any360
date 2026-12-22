import sys, zlib, struct
def load(p):
    d=open(p,'rb').read(); i=8; idat=b''; 
    while i<len(d):
        n,=struct.unpack('>I',d[i:i+4]); t=d[i+4:i+8]; c=d[i+8:i+8+n]; i+=12+n
        if t==b'IHDR': w,h,bd,ct=struct.unpack('>IIBB',c[:10])
        elif t==b'IDAT': idat+=c
    bpp={6:4,2:3,0:1,4:2}[ct]; raw=zlib.decompress(idat); s=w*bpp; out=bytearray(); prev=bytearray(s); o=0
    for y in range(h):
        f=raw[o]; line=bytearray(raw[o+1:o+1+s]); o+=1+s
        for x in range(s):
            a=line[x-bpp] if x>=bpp else 0; b=prev[x]; c=prev[x-bpp] if x>=bpp else 0
            if f==1: line[x]=(line[x]+a)&255
            elif f==2: line[x]=(line[x]+b)&255
            elif f==3: line[x]=(line[x]+((a+b)>>1))&255
            elif f==4:
                pa=abs(b-c); pb=abs(a-c); pc=abs(a+b-2*c); pr=a if pa<=pb and pa<=pc else (b if pb<=pc else c); line[x]=(line[x]+pr)&255
        out+=line; prev=line
    return w,h,bpp,out
w,h,bpp,a=load(sys.argv[1]); _,_,_,b=load(sys.argv[2])
px=0; mx=0; x0=y0=10**9; x1=y1=-1
for i in range(0,len(a),bpp):
    dd=max(abs(a[i+k]-b[i+k]) for k in range(bpp))
    if dd:
        px+=1; mx=max(mx,dd); p=i//bpp; x,y=p%w,p//w; x0=min(x0,x);x1=max(x1,x);y0=min(y0,y);y1=max(y1,y)
print(f'{w}x{h} differ {px} ({100*px/(w*h):.3f}%) max {mx} box {x0},{y0}-{x1},{y1}')
if len(sys.argv) > 3:
    n=0
    for i in range(0,len(a),bpp):
        if a[i:i+bpp]!=b[i:i+bpp]:
            p=i//bpp; print('pixel', p%w, p//w, tuple(a[i:i+bpp]), tuple(b[i:i+bpp])); n+=1
            if n>=int(sys.argv[3]): break
