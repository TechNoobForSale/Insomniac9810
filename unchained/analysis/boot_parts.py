"""boot_parts.py <before> <after> <Image>: compares two boot images part by part, and the kernel with our Image"""
import struct, sys
def parts(p):
    b = open(p, 'rb').read()
    ks, ka, rs, ra, ss, sa, ta, ps, dt = struct.unpack('<9I', b[8:44])
    pg = lambda x: (x + ps - 1) // ps * ps
    o = ps + pg(ks); r = b[o:o+rs]; o += pg(rs) + pg(ss)
    return {'kernel': b[ps:ps+ks], 'ramdisk': r, 'device tree': b[o:o+dt], 'start line and name': b[48:64] + b[64:576]}
a, c = parts(sys.argv[1]), parts(sys.argv[2])
for n in a:
    print('%-20s %9d %9d %s' % (n, len(a[n]), len(c[n]), 'same' if a[n] == c[n] else 'changed'))
print('the kernel in it is our Image:', c['kernel'] == open(sys.argv[3], 'rb').read())
