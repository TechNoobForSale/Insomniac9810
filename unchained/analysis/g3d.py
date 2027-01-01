# g3d.py <acpm.bin>: the power chip's own answer to GPU requests: does a new voltage in the 598 MHz row arrive?
import struct,sys
import os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import emu_mif as e
base=bytearray(open(sys.argv[1],'rb').read())
w=lambda d,o: struct.unpack_from('<I',d,o)[0]
h=lambda d,o: struct.unpack_from('<H',d,o)[0]
DOM=0x1cb40+4*0x24; HD=w(base,DOM)
n=base[HD+1]; rv=0x1d300+h(base,HD+20)
rows=[(w(base,rv+8*i),w(base,rv+8*i+4)) for i in range(n)]
print('G3D supply',base[DOM+8],'sub',base[DOM+9],'now',w(base,DOM+12),'margin',w(base,DOM+16)); print(rows)
i598=[r[0] for r in rows].index(598000)
def req(img,khz,cur=None):
    img=bytearray(img)
    if cur: struct.pack_into('<I',img,DOM+12,cur)
    r=e.run(img,0,0,entry=0x18810,args=(4,khz),preset=e.REAL)
    v=[x for x in r['volts']]
    clk=[(e.name(a),hex(x)) for a,x in r['log'] if a not in('volt','read')]
    return r,v,clk
def margin(img,uv,cur):
    img=bytearray(img); struct.pack_into('<I',img,DOM+12,cur)
    r=e.run(img,0,0,entry=0x188f8,args=(4,uv),preset=e.REAL)
    return r,r['volts']
def patched(uv):
    img=bytearray(base); struct.pack_into('<I',img,rv+8*i598+4,uv); return img
for title,img,khz,cur in (('572 to 598, stock row',base,598000,572000),('572 to 598, row at 768.75 mV',patched(768750),598000,572000),('598 to 598, row at 768.75 mV',patched(768750),598000,598000),('598 to 572',base,572000,598000),('598 to 727 (game mode)',base,727000,598000),('727 to 598 after game mode',base,598000,727000)):
    r,v,clk=req(img,khz,cur)
    print('%-34s ret %s %s volts %s, now %d'%(title,r['ret'],r['err'],v,w(r['sram'],DOM+12)))
    print('      ',clk[:16])
for uv in (0,50000,-25000 & 0xffffffff):
    r,v=margin(patched(768750),uv,598000); print('margin %d at 598, row at 768.75: volts %s ret %s %s'%(uv if uv<1<<31 else uv-(1<<32),v,r['ret'],r['err']))
