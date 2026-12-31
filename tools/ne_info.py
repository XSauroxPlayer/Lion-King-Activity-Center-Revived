import struct,sys,glob,os,re
def ne(p):
    d=open(p,'rb').read()
    if d[:2]!=b'MZ': return print(os.path.basename(p),len(d),'non MZ')
    o=struct.unpack_from('<I',d,0x3c)[0]
    if d[o:o+2]!=b'NE': return print(os.path.basename(p),len(d),d[o:o+2])
    nseg,nmod=struct.unpack_from('<HH',d,o+0x1c); segt,rest,resn,modt,impt=struct.unpack_from('<HHHHH',d,o+0x22)
    al=struct.unpack_from('<H',d,o+0x32)[0]; ver=d[o+0x3f],d[o+0x3e]; flags=struct.unpack_from('<H',d,o+0xc)[0]
    def nm(off): q=o+impt+off; return d[q+1:q+1+d[q]].decode('latin1')
    mods=[nm(struct.unpack_from('<H',d,o+modt+2*i)[0]) for i in range(nmod)]
    imp={m:set() for m in mods}; ends=0; code=0
    for i in range(nseg):
        so,sl,sf,_=struct.unpack_from('<HHHH',d,o+segt+8*i); s=so<<al; L=sl or 65536
        if so and not sf&1: code+=L
        ends=max(ends,s+L)
        if sf&0x100 and so:
            r=s+L
            if r+2>len(d): imp.setdefault('TRONCATO',set()).add(i); continue
            n=struct.unpack_from('<H',d,r)[0]
            for k in range(n):
                q=r+2+8*k
                if q+8>len(d): imp.setdefault('TRONCATO',set()).add(i); break
                a,f,so2,m,e=struct.unpack_from('<BBHHH',d,q)
                if f&3==1: imp[mods[m-1]].add(e)
                elif f&3==2: imp[mods[m-1]].add(nm(e))
                if f&3==3: imp.setdefault('FPU',set()).add(1)
    # risorse
    rt=o+resn; ral=struct.unpack_from('<H',d,rt)[0]; q=rt+2; res={}
    if resn<rest:
        while q<len(d):
            t,c=struct.unpack_from('<HH',d,q)
            if not t: break
            q+=8
            for k in range(c):
                ro,rl=struct.unpack_from('<HH',d,q); q+=12
                ends=max(ends,(ro<<ral)+(rl<<ral)); res[t&0x7fff if t&0x8000 else 's%d'%t]=res.get(t&0x7fff if t&0x8000 else 's%d'%t,0)+1
    print('%-13s %7d win%d.%d code %6d %s %s risorse %s'%(os.path.basename(p),len(d),ver[0],ver[1],code,'INTERO' if ends<=len(d)+(1<<ral) else 'FINE A %d!'%ends,' '.join('%s:%d'%(m,len(v)) for m,v in imp.items()),res))
    return imp
if __name__=='__main__':
    al={}
    for p in sys.argv[1:]:
        i=ne(p)
        for m,v in (i or {}).items(): al.setdefault(m,{}).setdefault(os.path.basename(p),v)
    print()
    for m in al:
        if m.upper() not in ('KERNEL','USER','GDI','FPU'): print(m,{k:sorted(map(str,v)) for k,v in al[m].items()})
