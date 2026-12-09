import struct,sys,os
class Disc:
    def __init__(s,path):
        s.f=open(path,'rb'); s.f.seek(0,2); s.n=s.f.tell()//2352
    def sec(s,lba):
        s.f.seek(lba*2352+16); return s.f.read(2048)
    def read(s,lba,cnt):
        return b''.join(s.sec(lba+i) for i in range(cnt))
def be(b,o): return struct.unpack('>I',b[o:o+4])[0]
def walk(d,lba,path,out,seen=None):
    # directory: blocks chained via next-block in header
    size=None
    blk=d.sec(lba)
    nxt=struct.unpack('>i',blk[0:4])[0]
    # read whole dir: header +  entries; dir may span blocks (next offset relative)
    blocks=[blk]; cur=lba
    while nxt!=-1:
        cur=lba+nxt if False else cur+nxt if False else lba+nxt
        blocks.append(d.sec(cur)); nxt=struct.unpack('>i',blocks[-1][0:4])[0]
        if len(blocks)>64:break
    for bi,b in enumerate(blocks):
        first=be(b,16); end=be(b,12)
        o=first
        while o<2048-72:
            fl=be(b,o); ident=be(b,o+4); typ=b[o+8:o+12]; bsz=be(b,o+12); blen=be(b,o+16); nbl=be(b,o+20)
            burst=be(b,o+24); gap=be(b,o+28)
            name=b[o+32:o+64].split(b'\0')[0].decode('latin1')
            last=be(b,o+64); copies=[be(b,o+68+4*i) for i in range(last+1)]
            kind=fl&0xFF
            out.append((path+name,kind,typ,bsz,blen,nbl,copies[0],ident,fl))
            if kind==7: # dir
                walk(d,copies[0],path+name+'/',out)
            if fl&0x80000000: break
            o+=68+4*(last+1)
if __name__=='__main__':
    d=Disc(sys.argv[1]); v=d.sec(0)
    print('label',v[40:72].split(b'\0')[0],'bs',be(v,76),'blocks',be(v,80),'root',be(v,84),be(v,88),'copies',be(v,96),[be(v,100+4*i) for i in range(be(v,96)+1)])
    out=[]; walk(d,be(v,100),'',out)
    dest=sys.argv[2] if len(sys.argv)>2 else None
    tot=0
    for p,k,t,bsz,blen,nbl,lba,ident,fl in out:
        print(f'{p:60s} k={k:3d} {t!r} len={blen:10d} lba={lba}')
        if dest and k!=7:
            fn=os.path.join(dest,p); os.makedirs(os.path.dirname(fn),exist_ok=True)
            data=d.read(lba,(blen+bsz-1)//bsz)[:blen] if bsz==2048 else None
            if data is None: print('  skip bs',bsz); continue
            open(fn,'wb').write(data); tot+=blen
    print('files',len(out),'extracted bytes',tot)
