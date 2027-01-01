#!/usr/bin/env python3
"""ect_timing.py <bootloader_sdb.img>: RAM timing sets of Samsung's parameter block (ECT, NEWTIME)."""
import struct, sys
d = open(sys.argv[1], 'rb').read(); base = d.find(b'PARA004x'); P = d[base:base + 0xa000]
u = lambda o: struct.unpack_from('<I', P, o)[0]
b = None
for i in range(u(12)):
    o = 16 + 12 * i
    if P[o+4:o+12].startswith(b'NEWTIME') or P[o:o+8].startswith(b'NEWTIME'): b = o
# contents: {name[?]} layout differs, take the offset that follows the name
o = P.find(b'NEWTIME'); b = u(o + 8)
def sets():
    n = u(b + 8); out = []
    for i in range(n):
        k, x, off = struct.unpack_from('<3I', P, b + 12 + 12 * i)
        t = b + off; mode, par, lev = struct.unpack_from('<3I', P, t)
        rows = [[u(t + 12 + 4 * (l * par + p)) for p in range(par)] for l in range(lev)] if mode != 2 else None
        out.append((k, x, mode, par, lev, t, rows))
    return out
if __name__ == '__main__':
    print('NEWTIME at', hex(b), struct.unpack_from('<3I', P, b))
    for k, x, mode, par, lev, t, rows in sets(): print('%8x %x mode %d params %d levels %d at %x' % (k, x, mode, par, lev, t))
