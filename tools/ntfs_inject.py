import struct, sys, os, datetime

path = sys.argv[1] if len(sys.argv) > 1 else 'disk/sample-ntfs.raw'
files = sys.argv[2:] or [
    ('README.TXT', b'NovaOS 64-bit NTFS volume\r\n\r\nThis file was injected into a real NTFS image.\r\nTry: ls, cat README.TXT, cat HELLO.TXT, ntfsinfo\r\n'),
    ('HELLO.TXT', b'Hello from NovaOS!\r\nNTFS read-only driver + AC97 audio + 1920x1080 framebuffer.\r\n'),
    ('ABOUT.TXT', b'NovaOS is a small x86-64 operating system built with NASM, MSVC and QEMU.\r\nIt boots as a UEFI application, switches to its own GDT/IDT/page tables,\r\nruns preemptive kernel threads, drives the GOP framebuffer and AC97 audio,\r\nand reads this NTFS volume through ATA PIO.\r\n'),
]

f = open(path, 'r+b')
bs = f.read(512)
assert bs[3:11] == b'NTFS    '
bps = struct.unpack_from('<H', bs, 0x0B)[0]
spc = bs[0x0D]
if spc and (spc & (spc - 1)) != 0:
    spc = 1 << (-struct.unpack_from('<b', bs, 0x0D)[0])
cluster = bps * spc
mft_lcn = struct.unpack_from('<Q', bs, 0x30)[0]
cpr = struct.unpack_from('<b', bs, 0x40)[0]
mft_rec_size = 1 << (-cpr) if cpr < 0 else cpr * cluster
cpi = struct.unpack_from('<b', bs, 0x44)[0]
idx_rec_size = 1 << (-cpi) if cpi < 0 else cpi * cluster

def read_at(off, n):
    f.seek(off); return f.read(n)

def write_at(off, data):
    f.seek(off); f.write(data)

def fixup(rec):
    usa_off, usa_cnt = struct.unpack_from('<HH', rec, 4)
    usa = rec[usa_off:usa_off+usa_cnt*2]
    out = bytearray(rec)
    for i in range(1, usa_cnt):
        end = i*512
        out[end-2:end] = usa[i*2:i*2+2]
    return bytes(out)

def apply_fixup(rec, usn=1):
    rec = bytearray(rec)
    usa_off, usa_cnt = struct.unpack_from('<HH', rec, 4)
    struct.pack_into('<H', rec, usa_off, usn)
    for i in range(1, usa_cnt):
        end = i*512
        struct.pack_into('<H', rec, usa_off+i*2, struct.unpack_from('<H', rec, end-2)[0])
        struct.pack_into('<H', rec, end-2, usn)
    return bytes(rec)

def decode_runs(data, run_off):
    runs=[]; lcn=0; p=run_off
    while p < len(data):
        h=data[p]; p+=1
        if h==0: break
        ln=h&0xF; on=h>>4
        length=int.from_bytes(data[p:p+ln],'little'); p+=ln
        if on:
            off=int.from_bytes(data[p:p+on],'little',signed=True); p+=on
            lcn+=off
            runs.append((lcn,length))
        else:
            runs.append((None,length))
    return runs

def get_attrs(rec):
    ao = struct.unpack_from('<H', rec, 20)[0]
    p=ao; out=[]
    while p+8 <= len(rec):
        typ, length = struct.unpack_from('<II', rec, p)
        if typ == 0xFFFFFFFF or length == 0: break
        nonres=rec[p+8]; name_len=rec[p+9]; name_off=struct.unpack_from('<H',rec,p+10)[0]
        name=rec[p+name_off:p+name_off+name_len*2].decode('utf-16le','replace') if name_len else ''
        a={'type':typ,'len':length,'nonres':nonres,'name':name,'off':p}
        if nonres:
            a['start_vcn']=struct.unpack_from('<Q',rec,p+16)[0]
            a['last_vcn']=struct.unpack_from('<Q',rec,p+24)[0]
            run_off=struct.unpack_from('<H',rec,p+32)[0]
            a['alloc']=struct.unpack_from('<Q',rec,p+40)[0]
            a['size']=struct.unpack_from('<Q',rec,p+48)[0]
            a['init']=struct.unpack_from('<Q',rec,p+56)[0]
            a['runs']=decode_runs(rec[p:p+length], run_off)
        else:
            a['size']=struct.unpack_from('<I',rec,p+16)[0]
            a['val_off']=struct.unpack_from('<H',rec,p+20)[0]
            a['value']=rec[p+a['val_off']:p+a['val_off']+a['size']]
        out.append(a); p += length
    return out

def read_mft(n):
    off = mft_lcn*cluster + n*mft_rec_size
    return fixup(read_at(off, mft_rec_size))

def write_mft(n, rec):
    off = mft_lcn*cluster + n*mft_rec_size
    assert len(rec) == mft_rec_size
    write_at(off, apply_fixup(rec))

def read_attr_data(a):
    if not a['nonres']:
        return a['value']
    data=bytearray()
    for lcn, cnt in a['runs']:
        if lcn is None:
            data += b'\0'*(cnt*cluster)
        else:
            data += read_at(lcn*cluster, cnt*cluster)
    return bytes(data[:a['size']])

mft0 = read_mft(0)
mft_attrs = get_attrs(mft0)
print('MFT attrs:')
for a in mft_attrs:
    print(f"  {a['type']:#x} {a['name']!r} nonres={a['nonres']} size={a.get('size')} runs={a.get('runs')}")

# MFT bitmap (0xB0)
bitmap_attr = [a for a in mft_attrs if a['type']==0xB0][0]
mft_bitmap = bytearray(read_attr_data(bitmap_attr))
print('MFT bitmap', len(mft_bitmap), mft_bitmap.hex())

# Find first free MFT records >= 24
used = set()
for i in range(len(mft_bitmap)*8):
    if mft_bitmap[i//8] & (1<<(i%8)):
        used.add(i)
print('used MFT records', sorted(used)[:40], '...')

# Root index allocation
root = read_mft(5)
root_attrs = get_attrs(root)
idx_alloc = [a for a in root_attrs if a['type']==0xA0][0]
idx_data = bytearray(read_attr_data(idx_alloc))
print('root index alloc runs', idx_alloc['runs'], 'size', len(idx_data))

# Parse INDX
blk = bytearray(idx_data[:idx_rec_size])
assert blk[:4] == b'INDX'
blk = bytearray(fixup(blk))
hdr = 24
entries_off = struct.unpack_from('<I', blk, hdr)[0]
index_len = struct.unpack_from('<I', blk, hdr+4)[0]
print('INDX entries_off', entries_off, 'index_len', index_len)
p = hdr + entries_off
end = hdr + index_len
entries = []
while p+16 <= end:
    fref, elen, klen, flags = struct.unpack_from('<QHHH', blk, p)
    if elen == 0: break
    if flags & 2:
        entries.append((fref, elen, klen, flags, blk[p:p+elen]))
        print('  END entry at', p, 'len', elen)
        break
    key = blk[p+16:p+16+klen]
    nlen = key[64]
    name = key[66:66+nlen*2].decode('utf-16le','replace')
    print(f'  entry {name!r} fref={fref:#x} elen={elen} klen={klen} flags={flags}')
    entries.append((fref, elen, klen, flags, blk[p:p+elen]))
    p += elen

# Build FILE_NAME key helper
def file_name_attr(parent, name, flags=0, alloc=0, size=0):
    nameb = name.encode('utf-16le')
    # FILE_NAME value: parent(8), 4 timestamps(32), alloc(8), size(8), flags(4), reparse(4), nlen(1), ns(1), name
    v = bytearray(66 + len(nameb))
    struct.pack_into('<Q', v, 0, parent)
    # timestamps: use 2026-01-01 in FILETIME
    ft = 133500000000000000
    for i in range(4):
        struct.pack_into('<Q', v, 8+i*8, ft)
    struct.pack_into('<Q', v, 40, alloc)
    struct.pack_into('<Q', v, 48, size)
    struct.pack_into('<I', v, 56, flags)
    struct.pack_into('<I', v, 60, 0)
    v[64] = len(name)
    v[65] = 1  # Win32
    v[66:] = nameb
    return bytes(v)

def make_attr_resident(typ, value, name='', attr_id=0):
    nb = name.encode('utf-16le') if name else b''
    name_off = 24 if nb else 0
    val_off = 24 + len(nb)
    val_off = (val_off + 7) & ~7
    length = (val_off + len(value) + 7) & ~7
    a = bytearray(length)
    struct.pack_into('<I', a, 0, typ)
    struct.pack_into('<I', a, 4, length)
    a[8] = 0
    a[9] = len(name)
    struct.pack_into('<H', a, 10, name_off)
    struct.pack_into('<H', a, 12, 0)
    struct.pack_into('<H', a, 14, attr_id)
    struct.pack_into('<I', a, 16, len(value))
    struct.pack_into('<H', a, 20, val_off)
    a[22] = 0
    a[23] = 0
    if nb:
        a[name_off:name_off+len(nb)] = nb
    a[val_off:val_off+len(value)] = value
    return bytes(a)

def make_record(recno, parent, name, data, flags=0):
    rec = bytearray(mft_rec_size)
    rec[0:4] = b'FILE'
    struct.pack_into('<HH', rec, 4, 0x30, 3)
    struct.pack_into('<Q', rec, 8, 0)  # LSN
    struct.pack_into('<H', rec, 16, 1) # sequence
    struct.pack_into('<H', rec, 18, 1) # link count
    struct.pack_into('<H', rec, 20, 0x38) # attr offset
    struct.pack_into('<H', rec, 22, 1)    # MFT record in use
    struct.pack_into('<I', rec, 24, 0) # bytes in use
    struct.pack_into('<I', rec, 28, mft_rec_size)
    struct.pack_into('<Q', rec, 32, 0) # base
    struct.pack_into('<H', rec, 40, 0) # next attr id
    # standard info (48 bytes)
    si = bytearray(48)
    ft = 133500000000000000
    for i in range(4): struct.pack_into('<Q', si, i*8, ft)
    struct.pack_into('<I', si, 32, 0)  # flags
    # security id etc zero
    attrs = make_attr_resident(0x10, bytes(si), attr_id=0)
    attrs += make_attr_resident(0x30, file_name_attr(parent, name, flags, 0, len(data)), attr_id=1)
    attrs += make_attr_resident(0x80, data, attr_id=2)
    attrs += struct.pack('<II', 0xFFFFFFFF, 0)
    attr_off = 0x38
    rec[attr_off:attr_off+len(attrs)] = attrs
    used = attr_off + len(attrs)
    used = (used + 7) & ~7
    struct.pack_into('<I', rec, 24, used)
    struct.pack_into('<I', rec, 28, mft_rec_size)
    # fixup placeholders at end of each sector
    return bytes(rec)

# choose records
next_rec = 16
new_entries = []
for name, data in files:
    while next_rec in used:
        next_rec += 1
    if next_rec >= len(mft_bitmap)*8:
        raise SystemExit('MFT bitmap too small')
    recno = next_rec
    used.add(recno)
    mft_bitmap[recno//8] |= 1 << (recno % 8)
    rec = make_record(recno, 5, name, data, flags=0)
    write_mft(recno, rec)
    print(f'wrote MFT record {recno} for {name} ({len(data)} bytes)')
    # index entry: FILE_NAME key
    key = file_name_attr(5, name, 0, 0, len(data))
    fref = (1 << 48) | recno
    entry = bytearray(16 + len(key))
    struct.pack_into('<Q', entry, 0, fref)
    struct.pack_into('<H', entry, 8, len(entry))
    struct.pack_into('<H', entry, 10, len(key))
    struct.pack_into('<H', entry, 12, 0)
    entry[16:16+len(key)] = key
    new_entries.append((name, bytes(entry)))

# rebuild INDX entries: existing non-END entries + new, sorted by uppercase name, then END
existing = [e for e in entries if not (e[3] & 2)]
end_entry = [e for e in entries if (e[3] & 2)][0]
all_entries = [(e[4][16:16+e[2]][66:66+e[4][16+64]*2].decode('utf-16le','replace'), e[4]) for e in existing]
all_entries += new_entries
all_entries.sort(key=lambda x: x[0].upper())
payload = b''.join(e for _, e in all_entries)
# end entry with no subnode
end = bytearray(16)
struct.pack_into('<Q', end, 0, 0)
struct.pack_into('<H', end, 8, 16)
struct.pack_into('<H', end, 10, 0)
struct.pack_into('<H', end, 12, 2)
payload += bytes(end)
new_index_len = entries_off + len(payload)
print('new index len', new_index_len, 'capacity', len(blk) - 24 - entries_off)
assert new_index_len <= len(blk) - 24
start = hdr + entries_off
blk[start:start+len(payload)] = payload
blk[start+len(payload):hdr+index_len] = b'\0'*(index_len-len(payload))
struct.pack_into('<I', blk, hdr+4, new_index_len)
struct.pack_into('<I', blk, hdr+8, idx_rec_size - 24)
# fixup for writing: recompute USA from current block (block currently has fixed-up bytes)
# We need to restore original sector tails. For simplicity, build a fresh block and apply fixup.
blk = apply_fixup(bytes(blk))
idx_data[:idx_rec_size] = blk
# write index allocation data back through its runs
pos = 0
for lcn, cnt in idx_alloc['runs']:
    n = min(cnt*cluster, len(idx_data)-pos)
    if n <= 0: break
    if lcn is not None:
        write_at(lcn*cluster, bytes(idx_data[pos:pos+n]))
    pos += n

# update MFT bitmap data (it is non-resident in this sample)
pos = 0
for lcn, cnt in bitmap_attr['runs']:
    n = min(cnt*cluster, len(mft_bitmap)-pos)
    if n <= 0: break
    if lcn is not None:
        write_at(lcn*cluster, bytes(mft_bitmap[pos:pos+n]))
    pos += n
print('updated MFT bitmap at', bitmap_attr['runs'])

f.close()
print('done')
