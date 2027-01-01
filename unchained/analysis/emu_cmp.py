#!/usr/bin/env python3
"""emu_cmp.py <acpm.bin> <kHz A> <kHz B> [from kHz]: what the firmware writes differently for two RAM speeds."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu_mif import run, name
img = open(sys.argv[1], 'rb').read(); frm = int(sys.argv[4]) if len(sys.argv) > 4 else 1014000
A, B = (run(img, frm, int(k)) for k in sys.argv[2:4])
for r in (A, B): print('ret', r['ret'], r['err'], 'writes', len(r['log']), 'volts', r['volts'])
skip = tuple('%s%d' % (b, c) for b in ('CMU_MIF', 'DREX', 'DREXPF', 'SYSREG_MIF', 'PHY') for c in (1, 2, 3))
import difflib
la, lb = ([x for x in r['log'] if x[0] != 'volt' and not name(x[0]).startswith(skip)] for r in (A, B))
m = difflib.SequenceMatcher(None, [a for a, _ in la], [a for a, _ in lb], autojunk=False)
for op, i1, i2, j1, j2 in m.get_opcodes():
    if op == 'equal':
        for (a, x), (_, y) in zip(la[i1:i2], lb[j1:j2]):
            if x != y: print('  %-16s %08x %08x' % (name(a), x, y))
    else:
        for a, x in la[i1:i2]: print('  %-16s %08x  only first' % (name(a), x))
        for a, y in lb[j1:j2]: print('  %-16s          %08x  only second' % (name(a), y))
