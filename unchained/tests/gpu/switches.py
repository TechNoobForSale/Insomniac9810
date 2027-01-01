# Sends every speed change of the GPU through the phone's own firmware code (emulated), with the stock table and with the longer one.
# switches.py <SRAM image> <folder with extended.bin and mid1.bin to mid4.bin>
import os, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'analysis'))
import emu_mif as e
T, CON0, DOM, HANDLER = 0x1d300, 0xa7400140, 0x1cb40 + 4 * 0x24, 0x18810
w = lambda d, o: struct.unpack_from('<I', d, o)[0]
h = lambda d, o: struct.unpack_from('<H', d, o)[0]
def table(d):       # {kHz: (uV, PLL word)}, fastest first, as the firmware finds it
    H = T + 96; n, mem, rv, tab = d[H + 1], h(d, H + 18), h(d, H + 20), h(d, H + 22); pll = h(d, T + mem)
    return {w(d, T + rv + 8 * i): (w(d, T + rv + 8 * i + 4), w(d, T + pll + 8 + 4 * d[T + tab + i])) for i in range(n)}
def go(d, f, t):
    img = bytearray(d); struct.pack_into('<I', img, DOM + 12, f)
    regs = dict(e.REAL); regs[CON0] = 0xa0000010 | table(d)[f][1]; regs[CON0 + 8] = 0x30000003
    r = e.run(img, 0, 0, entry=HANDLER, args=(4, t), preset=regs, supply={5: table(d)[f][0]})
    r['log'] = [x for x in r['log'] if x[0] != 'read']
    return r
fine = lambda r, t: r['err'] is None and r['ret'] == 0 and w(r['sram'], DOM + 12) == t
stock, new = (open(n, 'rb').read() for n in (sys.argv[1], sys.argv[2] + '/extended.bin'))
a, b = table(stock), table(new); total = 0
if '-v' in sys.argv:
    r = go(new, 598000, 1053000); print(r['ret'], r['err'], [(e.name(x), hex(v)) if x != 'volt' else ('volt', v[:2]) for x, v in r['log']])
for k, (uv, word) in b.items():
    m, p, s = word >> 16 & 1023, word >> 8 & 63, word & 7; mhz = 26 * m / p / 2 ** s
    ok = abs(mhz * 1000 - k) <= (1500 if k in a else 0) and 600 <= 26 * m / p <= 1200        # Samsung's own 385 MHz is 383.5
    print('  %7d kHz %8.2f mV  PLL %08x = %8.2f MHz, oscillator %7.1f%s' % (k, uv / 1000, word, mhz, 26 * m / p, '' if ok else '  WRONG')); total += not ok
bad = 0
for f in a:
    for t in a:
        x, y = go(stock, f, t), go(new, f, t); bad += not (fine(x, t) and fine(y, t) and x['log'] == y['log'])
print('  %d switches between stock speeds, different from stock: %d' % (len(a) ** 2, bad)); total += bad
bad = n = 0
for f in b:
    for t in b:
        if f == t or (f in a and t in a): continue
        r = go(new, f, t); n += 1; log = r['log']
        plls = [i for i, x in enumerate(log) if x[0] == CON0]; volts = [(i, x[1]) for i, x in enumerate(log) if x[0] == 'volt']
        good = fine(r, t) and len(volts) == 1 and volts[0][1][0] == 5 and volts[0][1][1] == b[t][0] and len(plls) > 0
        good = good and r['regs'][CON0] & 0x83ff3f07 == 0x80000000 | b[t][1] & 0x3ff3f07
        good = good and (volts[0][0] < plls[0] if t > f else volts[0][0] > plls[-1])        # voltage up before the clock, down after it
        # what the PLL is set to on the way: never anything but the old and the new speed
        good = good and all(log[i][1] & 0x3ff3f07 in (b[f][1] & 0x3ff3f07, b[t][1] & 0x3ff3f07) for i in plls)
        if not good: bad += 1; print('  WRONG', f, t, r['ret'], r['err'], volts, [hex(log[i][1]) for i in plls])
print('  %d switches with the new speeds, wrong: %d' % (n, bad)); total += bad
bad = 0
for i in range(1, 5):
    half = open(sys.argv[2] + '/mid%d.bin' % i, 'rb').read()
    for f in a:
        for t in a:
            if f != t: bad += go(stock, f, t)['log'] != go(half, f, t)['log']
print('  stock switches while the header is half written, different: %d' % bad); total += bad
sys.exit(total != 0)
