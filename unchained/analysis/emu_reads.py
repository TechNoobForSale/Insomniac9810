#!/usr/bin/env python3
"""emu_reads.py <acpm.bin> <kHz A> <kHz B> [from kHz]: which SRAM addresses the switch reads only for one of two speeds."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu_mif import run
img = open(sys.argv[1], 'rb').read(); frm = int(sys.argv[4]) if len(sys.argv) > 4 else 1014000
R = []
for k in sys.argv[2:4]:
    d = {}; r = run(img, frm, int(k), reads=d); R.append(d); print(k, 'ret', r['ret'], r['err'], 'addresses', len(d))
def show(t, d, other):
    print(t); run_, last = [], None
    for a in sorted(x for x in d if x not in other):
        sz, pcs = d[a]
        if last and a == last[1] + 0 and sz == last[2]: last[1] = a + sz; last[3] |= pcs
        else: last = [a, a + sz, sz, set(pcs)]; run_.append(last)
    for a, b, sz, pcs in run_:
        v = ' '.join('%0*x' % (2 * sz, int.from_bytes(img[x:x + sz], 'little')) for x in range(a, min(b, a + 8 * sz), sz))
        print('  %05x-%05x x%d  %-76s pc %s' % (a, b, sz, v, ','.join('%x' % p for p in sorted(pcs)[:4])))
show('only ' + sys.argv[2], R[0], R[1]); show('only ' + sys.argv[3], R[1], R[0])
