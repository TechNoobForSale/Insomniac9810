#!/usr/bin/env python3
"""Starts a kernel Image in QEMU's generic ARM64 machine and prints its log.

  qemu_boot.py <kernel tree or folder with Image and System.map> [--seconds 40]
               [--initrd file] [--dtb file] [--append "words"] [--load file@address]

The Exynos kernel has no driver for QEMU's serial port, so the log is taken out of
the guest's memory. Nothing of the phone's hardware exists here: this only shows that
the Image unpacks, links and starts, and that the generic parts work.
"""
import argparse, json, os, re, socket, struct, subprocess, sys, tempfile, time

def find(d, *names):
    for n in names:
        p = os.path.join(d, n)
        if os.path.exists(p):
            return p
    sys.exit('missing in %s: %s' % (d, ' or '.join(names)))

def qmp(sock, cmd):
    s = socket.socket(socket.AF_UNIX)
    for i in range(50):     # QEMU needs a moment to open it
        try: s.connect(sock); break
        except OSError: time.sleep(0.3)
    f = s.makefile('rw')
    f.readline()
    for c in ({'execute': 'qmp_capabilities'},
              {'execute': 'human-monitor-command', 'arguments': {'command-line': cmd}}):
        f.write(json.dumps(c) + '\n'); f.flush()
        while True:
            r = json.loads(f.readline())
            if 'return' in r or 'error' in r:
                break
    s.close()
    return r.get('return', r)

def records(raw, head, longhead):
    """printk records, oldest first as far as the buffer did not wrap"""
    pos, out = 0, []
    while pos + head <= len(raw):
        ts, ln, tl, dl, fac, lv = struct.unpack_from('<QHHHBB', raw, pos)
        if ln < head or ln > 4096 or ln % 4 or head + tl + dl > ln:
            break
        who = ''
        if longhead:
            name = raw[pos+16:pos+32].split(b'\0')[0].decode('latin1')
            who = '%s:%d' % (name, struct.unpack_from('<i', raw, pos+32)[0])
        out.append((ts / 1e9, lv >> 5, who, raw[pos+head:pos+head+tl].decode('latin1')))
        pos += ln
    return out

a = argparse.ArgumentParser()
a.add_argument('tree'); a.add_argument('--seconds', type=float, default=40)
a.add_argument('--initrd'); a.add_argument('--dtb'); a.add_argument('--append', default='')
a.add_argument('--load', action='append', default=[], help='file@address: puts a file into the memory map, e.g. the power firmware')
a.add_argument('--until', action='append', default=[], help='stop when this text is in the log')
a.add_argument('--kaslr', action='store_true', help='random load address, as on the phone (needs kaslr-seed in the device tree)')
a.add_argument('--icount', action='store_true', help='one instruction takes 1 ns of guest time, for counting instructions')
a.add_argument('--smp', default='4'); a.add_argument('--cpu', default='cortex-a57')
a = a.parse_args()

image = find(a.tree, 'arch/arm64/boot/Image', 'Image')
smap = find(a.tree, 'System.map')
head = open(image, 'rb').read(64)
if head[56:60] != b'ARMd':
    sys.exit('not an uncompressed ARM64 Image')
text_offset, = struct.unpack_from('<Q', head, 8)
sym = {}
for l in open(smap):
    v, t, n = l.split(maxsplit=2)
    sym.setdefault(re.sub(r'\.llvm\.\d+$', '', n.strip()), int(v, 16))
base = sym['_text']
load = 0x40000000 + text_offset
log_pa = sym['__log_buf'] - base + load

tmp = tempfile.mkdtemp(); sock = tmp + '/q'; out = tmp + '/log'
cmd = ['qemu-system-aarch64', '-M', 'virt,gic-version=2', '-cpu', a.cpu, '-smp', a.smp,
       '-m', '3072', '-nic', 'none', '-display', 'none', '-serial', 'none', '-monitor', 'none', '-no-reboot',
       '-qmp', 'unix:%s,server=on,wait=off' % sock, '-kernel', image,
       '-append', (('' if a.kaslr else 'nokaslr ') + 'loglevel=8 ' + a.append).strip()]
if a.icount: cmd += ['-icount', 'shift=0,sleep=off']
if a.initrd: cmd += ['-initrd', a.initrd]
if a.dtb: cmd += ['-dtb', a.dtb]
for l in a.load: cmd += ['-device', 'loader,file=%s,addr=%s,force-raw=on' % tuple(l.rsplit('@', 1))]
q = subprocess.Popen(cmd)
t0 = time.time(); log = []
try:
    while time.time() - t0 < a.seconds and q.poll() is None:
        time.sleep(1)
        if os.path.exists(out): os.remove(out)
        r = qmp(sock, 'pmemsave 0x%x 0x80000 "%s"' % (log_pa, out))
        if r: print('monitor:', r)
        raw = open(out, 'rb').read()
        new = max((records(raw, 40, 1), records(raw, 36, 1), records(raw, 16, 0)), key=len)
        if len(new) >= len(log): log = new
        if any(u in x[3] for x in log for u in a.until):
            time.sleep(1)
            break
finally:
    state = qmp(sock, 'info status') if q.poll() is None else 'QEMU ended with %s' % q.returncode
    if q.poll() is None: q.kill()
    q.wait()
for t, lv, who, text in log:
    print('%12.6f %d %-22s %s' % (t, lv, who, text))
print('== %d lines, %s' % (len(log), state.strip()))
