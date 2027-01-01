#!/usr/bin/env python3
"""The RAM controller's 29 timing words of the Exynos 9810, as formulas.
   ram_timing.py <acpm.bin>              checks them against all of Samsung's rows, bit by bit
   ram_timing.py <acpm.bin> <MHz> <row>  the words for any speed, with the read/write delay of Samsung's <row> MHz

The controller runs at half the RAM's clock. Plain times are rounded up to its clocks. What follows the RAM
chips' own delay settings (mode registers 1 and 2: RL, WL, nWR) has to stay with them."""
import struct, sys
ROWS = [2094, 2093, 2002, 1794, 1539, 1352, 1014, 933, 845, 676, 546, 533, 421]
RL = {1: 12, 2: 16, 3: 22, 5: 32, 6: 36, 7: 40}		# with read DBI, RAM clocks
WL = {1: 6, 2: 8, 3: 10, 5: 14, 6: 16, 7: 18}
NWR = {1: 10, 2: 16, 3: 20, 5: 30, 6: 34, 7: 40}
X = {1: 4, 2: 4, 3: 6, 5: 9, 6: 10, 7: 12}		# word 2, bits 31:24, and part of word 9
Y = {1: 15, 2: 17, 3: 18, 5: 21, 6: 24, 7: 25}		# word 8, bits 15:8

def up(a, b): return -(-a // b)

def words(mhz, k, const):
    """k: number of the delay setting (mode register 2, bits 2:0). const: words that no speed changes"""
    khz = round(mhz * 1000)
    c = lambda ns: up(round(ns * 1000) * khz, 2 * 10**9)		# controller clocks
    t = lambda ns: up(round(ns * 1000) * khz, 10**9)		# RAM clocks
    rl, wl, nwr = RL[k] // 2, WL[k] // 2, NWR[k] // 2
    rd = rl + c(6.5) + 1						# read data is fetched this late
    rr = up(RL[k] + t(3.5) + 8 + 2 + max(t(7.5), 8), 2)			# tRTRRD
    a = c(7.5)
    w = dict(const)
    w[0] = wl << 16 | c(21) << 8 | c(18)				# WL, tRPab, tRCD
    w[1] = nwr << 24 | max(a, 4) << 16 | c(63) << 8 | c(42)		# nWR, tRTP, tRC, tRAS
    w[2] = X[k] << 24 | c(30)						# tFAW
    w[4] = c(18) << 24 | max(a, 4) << 16 | max(a, 4) << 8
    w[5] = (rd + 1) << 16 | up(max(t(10), 8) + t(5), 2) << 8 | max(c(10), 5)	# tWTR
    w[8] = 0x800004 | Y[k] << 8
    w[9] = max(c(14), 5) << 24 | (wl + 5 + X[k]) << 16 | rr << 8 | c(30) + 2
    w[10] = c(66.75) << 24 | c(43.875) << 16 | c(22.875) << 8 | c(19.875)	# the same when hot: + 1.875 ns
    w[11] = c(19.875) << 8 | max(c(9.375), 4)
    w[12] = w[13] = c(90) << 16 | c(180)				# refresh, one bank and all banks
    w[14] = c(90) << 24 | c(90) << 16 | 8
    p = max(a, 3)
    w[15] = p << 24 | 2 << 16 | (p + 2) << 8 | p
    w[16] = (c(18) + 2) << 24 | (c(18) + 2) << 16 | max(a, 4) << 8 | max(a, 4)
    w[17] = c(187.5) + 2
    w[18] = c(5000 if k > 3 else 2500)
    w[21] = (rd + 22) << 24 | max(rr, 24) << 16 | c(100) << 8 | min(c(250), 255)
    w[22] = rr << 24 | (rd + 22) << 16 | (wl + 5 + X[k]) << 8 | max(rr, 24)
    w[24] = 1 << 16 | wl << 8 | rd
    w[25] = rd << 8 | wl - 1
    return [w[i] for i in range(29)]

def table(b):
    w = lambda o: struct.unpack_from('<I', b, o)[0]
    P = 0x1dc00
    t = lambda key, r, i: w(P + w(P + key + 4) + (r * w(P + key + 8) + i) * 4)
    return t

if __name__ == '__main__':
    t = table(open(sys.argv[1], 'rb').read())
    con = lambda r: {i: t(0xb0, r, i) for i in (3, 6, 7, 19, 20, 23, 26, 27, 28)}
    cls = lambda r: t(0xf0, r, 2) & 7
    if len(sys.argv) > 3:
        r = ROWS.index(int(sys.argv[3]))
        a = words(float(sys.argv[2]), cls(r), con(r))
        for i, v in enumerate(a):
            s = t(0xb0, r, i)
            print('%2d %08x  row %d: %08x %s' % (i, v, ROWS[r], s, '' if s == v else '<-'))
        sys.exit()
    bad = 0
    for r, m in enumerate(ROWS):
        a = words(m, cls(r), con(r))
        d = [(i, '%08x' % a[i], '%08x' % t(0xb0, r, i)) for i in range(29) if a[i] != t(0xb0, r, i)]
        bad += len(d)
        print('%4d MHz, delay setting %d: %s' % (m, cls(r), 'all 29 words as in Samsung\'s row' if not d else d))
    sys.exit(bool(bad))
