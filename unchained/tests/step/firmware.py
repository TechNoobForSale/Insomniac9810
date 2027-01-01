#!/usr/bin/env python3
"""firmware.py <fake.bin> <out.txt of run.sh>: puts what the module wrote into the SRAM image and lets the firmware's own
routine switch to the changed row. Checks PLL, ratio, source and voltage of each setting."""
import re, struct, sys, os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../analysis'))
from emu_mif import run, name
img = open(sys.argv[1], 'rb').read(); bad = 0; cmd = None
for l in open(sys.argv[2]):
    m = re.search(r"### '(.*)': (.*)", l)
    if m: cmd = m[1] if m[2].strip() == 'ok' else None; top = None
    m = re.search(r'TEST (top ram.*)', l)
    if m: top = m[1]
    m = re.match(r'[0-9.]+ TEST ((?:[0-9a-f]+=[0-9a-f]+ ?)+)\s*$', l)
    if not (m or 0) or not cmd: continue
    s = bytearray(img)
    for w in m[1].split(): a, v = (int(x, 16) for x in w.split('=')); struct.pack_into('<I', s, a, v)
    ram, uv, tm, road, iv = (int(x) for x in re.search(r'ram (\d+) MHz (\d+) uV timing (\d), road (\d+) MHz (\d+)', top).groups())
    for frm, to in ((1014000, 1794000), (1794000, 1014000), (1539000, 1794000), (546000, 1794000)):
        r = run(bytes(s), frm, to); log = r['log']; g = lambda n: [v for a, v in log if a != 'volt' and name(a) == n]
        if to == 1794000:
            pll = g('CMU_MIF0+120')[-1] >> 16 & 0x3ff; half = ram / 2
            got = dict(ret=r['ret'], ram=pll * 13 // 3, ratio=(g('CMU_TOP+3f30')[-1], g('CMU_TOP+3f40')[-1]), src=g('CMU_TOP+3c1c')[-1] >> 16 & 15, volt=[v for k, v in r['volts'] if k == 0][-1],
                       int_=[v for k, v in r['volts'] if k == 3][0], phy=(g('PHY*+bc') or g('PHY0+bc'))[-1])
            want = (got['ratio'][1] / got['ratio'][0]) / (half / (road or 1))
            ok = r['ret'] == 0 and not r['err'] and abs(got['ram'] - ram) <= 1 and abs(want - 1) < .002 and got['src'] == (0 if road == 1066 else 6) and got['volt'] == uv and got['int_'] == iv and got['phy'] == 0x70291f80
        else: got = dict(ret=r['ret'], volt=r['volts'][-2:]); ok = r['ret'] == 0 and not r['err']
        bad += not ok
        if frm == 1014000 or not ok: print('ok ' if ok else 'BAD', "'%s'" % cmd, frm // 1000, '->', to // 1000, got)
print('wrong:', bad)
