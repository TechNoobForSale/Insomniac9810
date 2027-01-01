import sys,struct
from capstone import *
d=open(sys.argv[1],'rb').read()
a=int(sys.argv[2],0); e=int(sys.argv[3],0)
md=Cs(CS_ARCH_ARM,CS_MODE_THUMB|CS_MODE_MCLASS); md.skipdata=True
def s(t):
    if 0x3000<=t<0x20000:
        r=d[t:t+24].split(b'\0')[0]
        if len(r)>=3 and all(32<=c<127 for c in r): return ' "%s"'%r.decode()
    return ''
for i in md.disasm(d[a:e],a):
    x=''
    if '[pc' in i.op_str and i.mnemonic.startswith('ldr'):
        try:
            off=int(i.op_str.split('#')[1].split(']')[0],0); t=((i.address+4)&~3)+off
            v=struct.unpack('<I',d[t:t+4])[0]; x=' ; =0x%08x%s'%(v,s(v))
        except Exception: pass
    print(f'{i.address:05x}: {i.mnemonic:8s} {i.op_str}{x}')
