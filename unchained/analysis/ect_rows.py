#!/usr/bin/env python3
"""ect_rows.py <bootloader_sdb.img> <key> [more keys]: one set of RAM timings, a column per speed."""
import sys, os
sys.argv, keys = sys.argv[:2], [int(k, 16) for k in sys.argv[2:]]
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ect_timing.py')).read().split("if __name__")[0])
N = '2094 2093 2002 1794 1539 1352 1014 933s 845 676 546 533s 421'.split()
for k, x, mode, par, lev, t, rows in sets():
    if k in keys:
        print('%x' % k); print('   ' + ' '.join('%8s' % n for n in N[:lev]))
        for p in range(par): print('%2d ' % p + ' '.join('%08x' % rows[l][p] for l in range(lev)))
