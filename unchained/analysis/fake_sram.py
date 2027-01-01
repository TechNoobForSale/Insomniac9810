#!/usr/bin/env python3
"""fake_sram.py <acpm_fw.bin> <bootloader_sdb.img> <out>: the firmware from the bootloader with tables made
from Samsung's parameter block, to try the tools before the real SRAM is there."""
import struct, sys, os
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ect_timing.py')).read().split("if __name__")[0]
out = sys.argv[3]; fw = bytearray(open(sys.argv[1], 'rb').read().ljust(0x30000, b'\0')); sys.argv = [sys.argv[0], sys.argv[2]]
exec(src)
S = {k: (par, lev, rows) for k, x, mode, par, lev, t, rows in sets()}
p32 = lambda o, *v: struct.pack_into('<%dI' % len(v), fw, o, *v)
# speed table: MIF only, the other 9 clocks are empty copies
B = 0x1d300; rates = [2094, 2093, 2002, 1794, 1539, 1352, 1014, 845, 676, 546, 421]
volts = [712500, 712500, 712500, 737500, 662500, 631250, 600000, 587500, 581250, 581250, 581250]
gear = [(1000,898),(1000,981),(933,1001),(1000,841),(800,770),(672,666),(534,507),(423,423),(338,338),(273,273),(211,211)]
tab = ['0 0 0 0 6 1 0','0 0 1 0 0 1 0','1 0 1 0 1 1 0','2 0 1 0 0 1 0','3 0 1 0 2 1 0','4 0 1 0 4 3 0','5 0 1 0 0 4 1','10 6 1 1 1 6 1','10 7 1 1 1 5 1','10 8 1 1 1 4 1','10 9 1 1 1 3 1']
o_mem, o_rv, o_tab, o_gear, o_p1, o_p2, o_p3 = 0x140, 0x150, 0x1b0, 0x200, 0x230, 0x270, 0x2a0
for d in range(13):
    struct.pack_into('<BBBBBBHBBBBHHHHHH', fw, B + 24 * d, 2, 11, 7, 3, 2, 2, o_gear, 3, 0, 0, 0, 0, 0, 0, o_mem, o_rv, o_tab)
struct.pack_into('<7H', fw, B + o_mem, o_p1, o_p2, o_p3, 0x10a4, 0x102c, 0x18a0, 0x1828)
for i in range(11):
    p32(B + o_rv + 8 * i, rates[i] * 1000, volts[i]); fw[B + o_tab + 7 * i:B + o_tab + 7 * i + 7] = bytes(int(x) for x in tab[i].split())
    struct.pack_into('<2H', fw, B + o_gear + 4 * i, *gear[i])
pms = lambda p, m, s=0: m << 16 | p << 8 | s
p32(B + o_p1, 0x1b800120); struct.pack_into('<2H', fw, B + o_p1 + 4, 150, 11); p32(B + o_p1 + 8, pms(3,483), pms(3,462), pms(3,414), pms(5,592), pms(3,312), pms(3,234), 0, 0, 0, 0, 0)
p32(B + o_p2, 0x1a2401a0); struct.pack_into('<2H', fw, B + o_p2 + 4, 150, 10); p32(B + o_p2 + 8, *[pms(4, 287)] * 10)
p32(B + o_p3, 0x1a2402a0); struct.pack_into('<2H', fw, B + o_p3 + 4, 150, 2); p32(B + o_p3 + 8, pms(13, 583), pms(13, 320))
# INT: its own speeds and voltages
o_int = 0x2c0; int_rows = [(534000, 793750), (400000, 725000), (336000, 700000), (267000, 675000), (178000, 650000), (107000, 625000)]
struct.pack_into('<BB', fw, B + 24, 2, 6); struct.pack_into('<H', fw, B + 24 + 20, o_int)
for i, r in enumerate(int_rows): p32(B + o_int + 8 * i, *r)
# RAM parameters: directory at 0x1dc00, the sets of type 8010640400132
D = 0x1dc00; at = 0x160; p32(D, 0x40400132, 0x80106)
for i, k in enumerate((0xac7, 0xaa1, 0xab3, 0xb4, 0xca4, 0xcb2, 0xda1, 0xdb1, 0xdc1, 0xdd1, 0xde1)):
    par, lev, rows = S[k]; p32(D + 0xb0 + 16 * i, k, at, par, lev)
    for r in rows: p32(D + at, *r); at += 4 * par
p32(D + 0x10, at)
# training: recognisable numbers
for c in range(4):
    t = 0x1ec00 + 0x238 * c; p32(0x1d068 + 4 * c, t)
    for i in range(0x40): p32(t + 4 * i, 0x01000100)
    for l in range(11):
        fw[t + 0x148 + 4 * l:t + 0x14c + 4 * l] = bytes([l] * 4) if l > 2 else bytes(4)
        fw[t + 0x174 + 4 * l:t + 0x178 + 4 * l] = bytes([l] * 4) if l > 2 else bytes(4)
fw[0x1cff8 + 0xe] = 2
# framework functions: a table full of "return"
p32(0x1d1d0, B, 0, 0, B + 0x800); fw[0x1d1e0] = 1
p32(0x2f000, 0x47704770); p32(0x2f018, 0x2f040); [p32(0x2f040 + 4 * i, 0x2f001) for i in range(16)]
p32(0x1d1c0, 0x2f010); p32(0x1d1bc, 0x2f100); p32(0x1d1b8, 0x2f200); p32(0x1d1f0, 0x1d200)
for i in range(13): p32(0x1cb40 + 0x24 * i, B + 24 * i)
open(out, 'wb').write(fw)
print('tables made, RAM parameters end at', hex(D + at))
