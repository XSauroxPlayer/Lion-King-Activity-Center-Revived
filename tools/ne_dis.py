# ne_dis.py file.exe -> disassembly with imported names and strings (static, python -I)
import struct,sys,os,re,capstone
SPEC=os.path.join(os.path.dirname(os.path.abspath(__file__)),'spec.txt')
N={}
if os.path.exists(SPEC):
    for l in open(SPEC):
        m,o,n=l.split(); N[(m,int(o))]=n
def dis(p,out):
    d=open(p,'rb').read(); o=struct.unpack_from('<I',d,0x3c)[0]
    nseg,nmod=struct.unpack_from('<HH',d,o+0x1c); segt,rest,resn,modt,impt=struct.unpack_from('<HHHHH',d,o+0x22)
    al=struct.unpack_from('<H',d,o+0x32)[0]; ds=struct.unpack_from('<H',d,o+0xe)[0]; ip,cs=struct.unpack_from('<HH',d,o+0x14)
    nm=lambda off:d[o+impt+off+1:o+impt+off+1+d[o+impt+off]].decode('latin1')
    mods=[nm(struct.unpack_from('<H',d,o+modt+2*i)[0]) for i in range(nmod)]
    segs=[]
    for i in range(nseg):
        so,sl,sf,_=struct.unpack_from('<HHHH',d,o+segt+8*i); segs.append((so<<al,sl or 65536,sf))
    data=d[segs[ds-1][0]:][:segs[ds-1][1]] if ds else b''
    def st(v):
        m=re.match(rb'[\x20-\x7e\t\n]{3,60}',data[v:v+60]) if 0<v<len(data) else None
        return repr(m.group().decode()) if m else ''
    f=open(out,'w'); f.write('entry %d:%04x dataseg %d\n'%(cs,ip,ds))
    md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_16); md.skipdata=True
    for i,(s,L,sf) in enumerate(segs):
        if sf&1: continue
        b=d[s:s+L]; rel={}
        if sf&0x100:
            r=s+L; n=struct.unpack_from('<H',d,r)[0]
            for k in range(n):
                a,fl,so2,m,e=struct.unpack_from('<BBHHH',d,r+2+8*k); t=fl&3
                name={0:lambda:'seg%d:%04x'%(m&255,e),1:lambda:'%s.%s'%(mods[m-1],N.get((mods[m-1],e),e)),2:lambda:'%s.%s'%(mods[m-1],nm(e)),3:lambda:'FPU'}[t]()
                q=so2; seen=set()
                while q!=0xffff and q not in seen and q+2<=L:
                    seen.add(q); rel[q]=(a,name)
                    if fl&4 or t==3: break
                    q=struct.unpack_from('<H',b,q)[0]
        f.write('\n==== seg %d len %x\n'%(i+1,L))
        for x in md.disasm(b,0):
            c=[]
            for q in range(x.address,x.address+x.size):
                if q in rel: c.append(rel[q][1])
            if not c:
                for v in re.findall(r'0x([0-9a-f]+)',x.op_str):
                    z=st(int(v,16))
                    if z and x.mnemonic in('push','mov','lea'): c.append(z)
            f.write('%04x  %-7s %-28s %s\n'%(x.address,x.mnemonic,x.op_str,('; '+' '.join(c)) if c else ''))
for p in sys.argv[2:]: dis(p,os.path.join(sys.argv[1],os.path.basename(p).split('.')[0]+'.asm'))
