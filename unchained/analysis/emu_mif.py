#!/usr/bin/env python3
"""emu_mif.py <acpm.bin> <from kHz> <to kHz> [--all]     (needs unicorn)

Runs the power firmware's own RAM switch routine (Exynos 9810, DVFS plugin of 13 Feb 2018,
routine 0x19448) on a copy of its SRAM and prints every register it writes. As a module:
run(image bytes, from, to) -> dict(ret, err, log, volts, sram).
"""
import struct, sys
from unicorn import *
from unicorn.arm_const import *

SWITCH, LOG, DOM0 = 0x19448, 0x16ca8, 0x1cb40
OPS = 0x1cf74                     # regulator and clock functions of the framework
SIZE = 0x30000
BLOCKS = {0xaa240000: 'CMU_TOP', 0xaa020000: 'CMU_CORE', 0xa4060000: 'PMU', 0xa4100000: 'MBOX', 0xaa010000: 'SYSREG', 0xaa020000: 'CMU_CORE'}
for c in range(4):
    BLOCKS[0xab800000 + c * 0x100000] = 'CMU_MIF%d' % c
    BLOCKS[0xab810000 + c * 0x100000] = 'SYSREG_MIF%d' % c
    BLOCKS[0xab830000 + c * 0x100000] = 'DREX%d' % c
    BLOCKS[0xab840000 + c * 0x100000] = 'DREXPF%d' % c
    BLOCKS[0xab850000 + c * 0x100000] = 'PHY%d' % c
BLOCKS[0xaa238000] = 'DREX*'; BLOCKS[0xaa234000] = 'PHY*'; BLOCKS[0xaa23c000] = 'DREXPF*'

def name(a):
    for mask in (0xffffc000, 0xffff0000):
        b = BLOCKS.get(a & mask)
        if b: return '%s+%x' % (b, a & ~mask)
    return '%08x' % a

# CMU_TOP as it was on the phone: SHARED0 to 4, and how each of them is started (+0x48: 1 when asked for, 2 always)
REAL = {0xaa240120: 0xa1480410, 0xaa2401a0: 0xa11f0410, 0xaa240220: 0xa1900d10, 0xaa2402a0: 0x81400d10, 0xaa240320: 0xa0cd0810,
        0xaa240168: 0x30000003, 0xaa2401e8: 0x10000001, 0xaa240268: 0x10000001, 0xaa2402e8: 0x10000001, 0xaa240368: 0x10000001}
def run(img, frm, to, trace=None, entry=SWITCH, args=None, limit=4000000, reads=None, preset=None, regreads=None, supply=None):
    u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    u.mem_map(0, SIZE); u.mem_write(0, bytes(img[:SIZE]).ljust(SIZE, b'\0'))
    u.mem_map(0x20000000, 0x10000); u.mem_map(0xe000e000, 0x1000)
    regs, log, volts, cur = dict(preset or {}), [], [], dict(supply or {})     # supply: {number: uV now}, the firmware compares with it
    def rd(uc, off, size, base):
        a = base + off; v = regs.get(a, 0)
        if regreads is not None: log.append(('read', (a, uc.reg_read(UC_ARM_REG_PC))))
        r = a & 0xfff
        if a & 0xfff00000 in (0xab800000, 0xab900000, 0xaba00000, 0xabb00000) and a & 0xfffff == 0x120: v |= 1 << 29      # locked
        if (a & 0xffff0000) == 0xaa240000 and 0x100 <= (a & 0xffff) < 0x400 and not a & 0x3f == 0: v |= 1 << 29
        if (a & 0xffcfc000) == 0xab830000 & 0xffcfc000:     # DREX: commands that clear themselves
            v &= {0x4: 0, 0x20: ~1, 0x50: ~(1 << 20)}.get(a & 0x3fff, ~0)
        return v & 0xffffffff
    def wr(uc, off, size, val, base):
        a = base + off; regs[a] = val; log.append((a, val))
        for cast, one in ((0xaa238000, 0xab830000), (0xaa234000, 0xab850000), (0xaa23c000, 0xab840000)):
            if (a & 0xffffc000) == cast:              # one write for all four channels
                for c in range(4): regs[one + c * 0x100000 + (a & 0x3fff)] = val
    for base in range(0xa0000000, 0xb0000000, 0x1000000): u.mmio_map(base, 0x1000000, rd, base, wr, base)
    w = lambda o: struct.unpack_from('<I', img, o)[0]
    stubs = {LOG: 'log'}
    for i, n in enumerate(('op0', 'op1', 'op2', 'op3', 'setvolt', 'getvolt', 'op6', 'op7')):
        p = w(OPS + 4 * i) & ~1
        if p: stubs[p] = n
    fw = w(0x1d1c0)                       # framework table: [fw]+8 -> functions, +0x1c
    if 0 < fw < SIZE - 8 and 0 < w(fw + 8) < SIZE - 0x24:
        for o in (0x1c, 0x20): stubs[w(w(fw + 8) + o) & ~1] = 'fw%x' % o
    stubs.pop(0, None)
    n = [0]
    def code(uc, pc, size, _):
        n[0] += 1
        if trace is not None: trace.append(pc)
        k = stubs.get(pc)
        if k:
            r = [uc.reg_read(UC_ARM_REG_R0 + i) for i in range(4)]
            if k == 'setvolt': cur[r[0]] = r[1]; volts.append((r[0], r[1])); log.append(('volt', r[:3]))
            uc.reg_write(UC_ARM_REG_R0, cur.get(r[0], 700000) if k == 'getvolt' else 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR) | 1)
    u.hook_add(UC_HOOK_CODE, code)
    if reads is not None:             # every data read from the SRAM: address -> (size, program counters)
        def onread(uc, acc, a, size, val, _): reads.setdefault(a, (size, set()))[1].add(uc.reg_read(UC_ARM_REG_PC))
        u.hook_add(UC_HOOK_MEM_READ, onread, begin=0, end=SIZE - 1)
    u.reg_write(UC_ARM_REG_SP, 0x20008000); u.reg_write(UC_ARM_REG_LR, 0x2ff01)
    for i, v in enumerate(args or (DOM0, frm, to)): u.reg_write(UC_ARM_REG_R0 + i, v)
    err = None
    try: u.emu_start(entry | 1, 0x2ff00, timeout=30 * UC_SECOND_SCALE, count=limit)
    except UcError as e: err = '%s at %x' % (e, u.reg_read(UC_ARM_REG_PC))
    if err is None and n[0] >= limit: err = 'endless loop at %x' % u.reg_read(UC_ARM_REG_PC)
    r = u.reg_read(UC_ARM_REG_R0)
    return dict(ret=r - (1 << 32) if r >> 31 else r, err=err, steps=n[0], log=log, volts=volts, regs=regs, sram=bytes(u.mem_read(0, SIZE)))

if __name__ == '__main__':
    img = open(sys.argv[1], 'rb').read()
    r = run(img, int(sys.argv[2]), int(sys.argv[3]))
    print('ret', r['ret'], 'err', r['err'], 'steps', r['steps'], 'writes', len(r['log']))
    for a, v in r['log']:
        if a == 'volt': print('  voltage of supply %d: %d uV' % (v[0], v[1])); continue
        if a == 'read': continue
        nm = name(a)
        if '--all' in sys.argv or nm.startswith(('CMU', 'volt', 'MBOX')): print('  %-18s %08x' % (nm, v))
