import struct, re, sys, glob, os

d = open(sys.argv[1], 'rb').read()
e = struct.unpack_from('<I', d, 0x3c)[0]
optsz = struct.unpack_from('<H', d, e + 20)[0]
opt = e + 24
nsec = struct.unpack_from('<H', d, e + 6)[0]
dirs = opt + 112
sec = e + 24 + optsz
secs = []
for i in range(nsec):
    raw = d[sec + i*40: sec + i*40 + 40]
    nm = raw[:8].rstrip(b'\0').decode()
    vs, va, rs, ro = struct.unpack_from('<IIII', raw, 8)
    secs.append((nm, va, vs, ro, rs))

def r2o(r):
    for nm, va, vs, ro, rs in secs:
        if va <= r < va + max(vs, rs):
            return ro + (r - va)
    return r

irva, isz = struct.unpack_from('<II', d, dirs + 8)
p = r2o(irva)
fns = []
while True:
    oft, ts, fc, nm, ft = struct.unpack_from('<IIIII', d, p)
    if not (oft or nm or ft):
        break
    t = r2o(oft or ft)
    while True:
        v = struct.unpack_from('<Q', d, t)[0]
        if not v:
            break
        s2 = r2o(v & 0x7fffffff)
        fns.append(d[s2+2:d.index(b'\0', s2+2)].decode())
        t += 8
    p += 20

src = ''
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
files = ['kernel/pe.cpp', 'kernel/dll.cpp'] + [
    os.path.relpath(p, root) for p in sorted(glob.glob(os.path.join(root, 'kernel/win32_*.inc')))]
for fn in files:
    src += open(os.path.join(root, fn), encoding='utf-8').read()
table = set(re.findall(r'\{ "([A-Za-z0-9_]+)",\s*reinterpret_cast', src))
table |= set(re.findall(r'A\("([A-Za-z0-9_]+)"', src))
missing = sorted((set(fns) - table) - {''})
print('imports', len(fns), 'unique', len(set(fns)), 'tabled', len(table))
print('MISSING', missing)
trva, tsz = struct.unpack_from('<II', d, dirs + 9*8)
lrva, lsz = struct.unpack_from('<II', d, dirs + 10*8)
print('tls', hex(trva), tsz, 'loadcfg', hex(lrva), lsz)
