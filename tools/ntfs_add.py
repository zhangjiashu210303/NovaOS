"""
Add files to a bare NTFS volume image.

Unlike ntfs_inject.py this version supports files whose data does not fit in
the MFT record: it allocates clusters through $Bitmap, writes a non-resident
$DATA attribute with a run list, and appends the directory index entry.

Usage:
    python ntfs_add.py disk/ntfs.img NAME=PATH [NAME=PATH ...]

If NAME is omitted the uppercase basename of PATH is used.  Entries that
already exist in the root directory are skipped, so the tool is safe to run
more than once.
"""

import struct
import sys
import os

path = sys.argv[1] if len(sys.argv) > 1 else 'disk/ntfs.img'
specs = sys.argv[2:]

replace = False
files = []
for s in specs:
    if s in ('--replace', '-r'):
        replace = True
        continue
    if '=' in s:
        name, p = s.split('=', 1)
    else:
        name, p = os.path.basename(s), s
    with open(p, 'rb') as fh:
        files.append((name.upper(), fh.read()))
if not files:
    raise SystemExit('no files given (use NAME=PATH)')

f = open(path, 'r+b')
bs = f.read(512)
assert bs[3:11] == b'NTFS    ', 'not an NTFS volume'
bps = struct.unpack_from('<H', bs, 0x0B)[0]
spc = bs[0x0D]
if spc and (spc & (spc - 1)) != 0:
    spc = 1 << (-struct.unpack_from('<b', bs, 0x0D)[0])
cluster = bps * spc
total_sectors = struct.unpack_from('<Q', bs, 0x28)[0]
total_clusters = total_sectors // spc
mft_lcn = struct.unpack_from('<Q', bs, 0x30)[0]
cpr = struct.unpack_from('<b', bs, 0x40)[0]
mft_rec_size = 1 << (-cpr) if cpr < 0 else cpr * cluster
cpi = struct.unpack_from('<b', bs, 0x44)[0]
idx_rec_size = 1 << (-cpi) if cpi < 0 else cpi * cluster


def read_at(off, n):
    f.seek(off)
    return f.read(n)


def write_at(off, data):
    f.seek(off)
    f.write(data)


def fixup(rec):
    usa_off, usa_cnt = struct.unpack_from('<HH', rec, 4)
    out = bytearray(rec)
    for i in range(1, usa_cnt):
        end = i * 512
        out[end - 2:end] = rec[usa_off + i * 2:usa_off + i * 2 + 2]
    return bytes(out)


def apply_fixup(rec, usn=1):
    rec = bytearray(rec)
    usa_off, usa_cnt = struct.unpack_from('<HH', rec, 4)
    struct.pack_into('<H', rec, usa_off, usn)
    for i in range(1, usa_cnt):
        end = i * 512
        struct.pack_into('<H', rec, usa_off + i * 2,
                         struct.unpack_from('<H', rec, end - 2)[0])
        struct.pack_into('<H', rec, end - 2, usn)
    return bytes(rec)


def decode_runs(data, run_off):
    runs = []
    lcn = 0
    p = run_off
    while p < len(data):
        h = data[p]
        p += 1
        if h == 0:
            break
        ln = h & 0xF
        on = h >> 4
        length = int.from_bytes(data[p:p + ln], 'little')
        p += ln
        if on:
            off = int.from_bytes(data[p:p + on], 'little', signed=True)
            p += on
            lcn += off
            runs.append((lcn, length))
        else:
            runs.append((None, length))
    return runs


def get_attrs(rec):
    ao = struct.unpack_from('<H', rec, 20)[0]
    p = ao
    out = []
    while p + 8 <= len(rec):
        typ, length = struct.unpack_from('<II', rec, p)
        if typ == 0xFFFFFFFF or length == 0:
            break
        nonres = rec[p + 8]
        name_len = rec[p + 9]
        name_off = struct.unpack_from('<H', rec, p + 10)[0]
        name = rec[p + name_off:p + name_off + name_len * 2].decode('utf-16le', 'replace') if name_len else ''
        a = {'type': typ, 'len': length, 'nonres': nonres, 'name': name, 'off': p}
        if nonres:
            a['run_off'] = struct.unpack_from('<H', rec, p + 32)[0]
            a['alloc'] = struct.unpack_from('<Q', rec, p + 40)[0]
            a['size'] = struct.unpack_from('<Q', rec, p + 48)[0]
            a['runs'] = decode_runs(rec[p:p + length], a['run_off'])
        else:
            a['size'] = struct.unpack_from('<I', rec, p + 16)[0]
            a['val_off'] = struct.unpack_from('<H', rec, p + 20)[0]
            a['value'] = rec[p + a['val_off']:p + a['val_off'] + a['size']]
        out.append(a)
        p += length
    return out


def read_mft(n):
    off = mft_lcn * cluster + n * mft_rec_size
    return fixup(read_at(off, mft_rec_size))


def write_mft(n, rec):
    off = mft_lcn * cluster + n * mft_rec_size
    assert len(rec) == mft_rec_size
    write_at(off, apply_fixup(rec))


def read_attr_data(a):
    if not a['nonres']:
        return a['value']
    data = bytearray()
    for lcn, cnt in a['runs']:
        if lcn is None:
            data += b'\0' * (cnt * cluster)
        else:
            data += read_at(lcn * cluster, cnt * cluster)
    return bytes(data[:a['size']])


def write_attr_data(a, data):
    pos = 0
    for lcn, cnt in a['runs']:
        n = min(cnt * cluster, len(data) - pos)
        if n <= 0:
            break
        if lcn is not None:
            write_at(lcn * cluster, bytes(data[pos:pos + n]))
        pos += n


def encode_runs(runs):
    out = bytearray()
    prev = 0
    for lcn, length in runs:
        lb = length.to_bytes(max(1, (length.bit_length() + 7) // 8), 'little')
        delta = lcn - prev
        obytes = None
        for ob in range(1, 9):
            try:
                cand = delta.to_bytes(ob, 'little', signed=True)
            except OverflowError:
                continue
            if int.from_bytes(cand, 'little', signed=True) == delta:
                obytes = cand
                break
        assert obytes is not None
        out += bytes([(len(obytes) << 4) | len(lb)]) + lb + obytes
        prev = lcn
    out += b'\x00'
    return bytes(out)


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
        a[name_off:name_off + len(nb)] = nb
    a[val_off:val_off + len(value)] = value
    return bytes(a)


def make_attr_nonresident(typ, data_size, alloc_size, runs, attr_id=0):
    runlist = encode_runs(runs)
    length = (64 + len(runlist) + 7) & ~7
    a = bytearray(length)
    struct.pack_into('<I', a, 0, typ)
    struct.pack_into('<I', a, 4, length)
    a[8] = 1                       # non-resident
    a[9] = 0
    struct.pack_into('<H', a, 10, 0)
    struct.pack_into('<H', a, 12, 0)
    struct.pack_into('<H', a, 14, attr_id)
    struct.pack_into('<Q', a, 16, 0)                       # start VCN
    last_vcn = (alloc_size // cluster) - 1 if alloc_size else 0
    struct.pack_into('<Q', a, 24, last_vcn)
    struct.pack_into('<H', a, 32, 64)                      # run list offset
    struct.pack_into('<H', a, 34, 0)
    struct.pack_into('<I', a, 36, 0)
    struct.pack_into('<Q', a, 40, alloc_size)
    struct.pack_into('<Q', a, 48, data_size)
    struct.pack_into('<Q', a, 56, data_size)
    a[64:64 + len(runlist)] = runlist
    return bytes(a)


def file_name_attr(parent, name, flags=0, alloc=0, size=0):
    nameb = name.encode('utf-16le')
    v = bytearray(66 + len(nameb))
    struct.pack_into('<Q', v, 0, parent)
    ft = 133500000000000000
    for i in range(4):
        struct.pack_into('<Q', v, 8 + i * 8, ft)
    struct.pack_into('<Q', v, 40, alloc)
    struct.pack_into('<Q', v, 48, size)
    struct.pack_into('<I', v, 56, flags)
    struct.pack_into('<I', v, 60, 0)
    v[64] = len(name)
    v[65] = 1
    v[66:] = nameb
    return bytes(v)


def make_record(recno, parent, name, data_attr, alloc_size, data_size):
    rec = bytearray(mft_rec_size)
    rec[0:4] = b'FILE'
    struct.pack_into('<HH', rec, 4, 0x30, 3)
    struct.pack_into('<Q', rec, 8, 0)
    struct.pack_into('<H', rec, 16, 1)
    struct.pack_into('<H', rec, 18, 1)
    struct.pack_into('<H', rec, 20, 0x38)
    struct.pack_into('<H', rec, 22, 1)
    struct.pack_into('<I', rec, 24, 0)
    struct.pack_into('<I', rec, 28, mft_rec_size)
    struct.pack_into('<Q', rec, 32, 0)
    struct.pack_into('<H', rec, 40, 0)
    si = bytearray(48)
    ft = 133500000000000000
    for i in range(4):
        struct.pack_into('<Q', si, i * 8, ft)
    attrs = make_attr_resident(0x10, bytes(si), attr_id=0)
    attrs += make_attr_resident(0x30, file_name_attr(parent, name, 0, alloc_size, data_size), attr_id=1)
    attrs += data_attr
    attrs += struct.pack('<II', 0xFFFFFFFF, 0)
    attr_off = 0x38
    rec[attr_off:attr_off + len(attrs)] = attrs
    used = (attr_off + len(attrs) + 7) & ~7
    assert used <= mft_rec_size, 'MFT record overflow'
    struct.pack_into('<I', rec, 24, used)
    return bytes(rec)


# --- read root index ($INDEX_ALLOCATION) ---------------------------------
root = read_mft(5)
root_attrs = get_attrs(root)
idx_alloc = [a for a in root_attrs if a['type'] == 0xA0][0]
idx_data = bytearray(read_attr_data(idx_alloc))

blk = bytearray(idx_data[:idx_rec_size])
assert blk[:4] == b'INDX'
blk = bytearray(fixup(blk))
hdr = 24
entries_off = struct.unpack_from('<I', blk, hdr)[0]
index_len = struct.unpack_from('<I', blk, hdr + 4)[0]
p = hdr + entries_off
end = hdr + index_len
entries = []
while p + 16 <= end:
    fref, elen, klen, flags = struct.unpack_from('<QHHH', blk, p)
    if elen == 0:
        break
    entries.append((fref, elen, klen, flags, bytes(blk[p:p + elen])))
    if flags & 2:
        break
    p += elen

def entry_name(raw, klen):
    key = raw[16:16 + klen]
    nlen = key[64]
    return key[66:66 + nlen * 2].decode('utf-16le', 'replace').upper()


existing_names = set()
existing_rec = {}
for fref, elen, klen, flags, raw in entries:
    if flags & 2:
        continue
    nm = entry_name(raw, klen)
    existing_names.add(nm)
    existing_rec[nm] = fref & 0xFFFFFFFFFFFF
print('existing:', sorted(existing_names))

# --- MFT bitmap -----------------------------------------------------------
mft0 = read_mft(0)
mft_attrs = get_attrs(mft0)
bitmap_attr = [a for a in mft_attrs if a['type'] == 0xB0][0]
mft_bitmap = bytearray(read_attr_data(bitmap_attr))
used_records = set(i for i in range(len(mft_bitmap) * 8)
                   if mft_bitmap[i // 8] & (1 << (i % 8)))

# --- cluster bitmap -------------------------------------------------------
bitmap_rec = read_mft(6)
bitmap_rec_attrs = get_attrs(bitmap_rec)
vol_bitmap_attr = [a for a in bitmap_rec_attrs if a['type'] == 0x80][0]
vol_bitmap = bytearray(read_attr_data(vol_bitmap_attr))
bitmap_capacity = min(total_clusters, len(vol_bitmap) * 8)
cursor = bitmap_capacity - 2   # keep the last cluster (backup boot sector) untouched


def is_used(c):
    return (vol_bitmap[c // 8] >> (c % 8)) & 1


def set_used(c):
    vol_bitmap[c // 8] |= (1 << (c % 8))


def alloc_clusters(n):
    global cursor
    got = []
    i = cursor
    while i >= 0 and len(got) < n:
        if not is_used(i):
            got.append(i)
            set_used(i)
        i -= 1
    if len(got) < n:
        raise SystemExit('not enough free clusters')
    cursor = i
    got.sort()
    runs = []
    for c in got:
        if runs and c == runs[-1][0] + runs[-1][1]:
            runs[-1] = (runs[-1][0], runs[-1][1] + 1)
        else:
            runs.append((c, 1))
    return got, runs


next_rec = 16
new_entries = []
for name, data in files:
    key_name = name.upper()
    replacing = key_name in existing_names
    if replacing:
        if not replace:
            print(f'skip {name}: already present (use --replace)')
            continue
        recno = existing_rec[key_name]
        print(f'replace {name}: reusing MFT record {recno}')
        # Free the old cluster run (leaked clusters are harmless but we can
        # recycle them) and drop its directory entry.
        old = read_mft(recno)
        for a in get_attrs(old):
            if a['type'] == 0x80 and a.get('nonres'):
                for lcn, cnt in a['runs']:
                    if lcn is None:
                        continue
                    for c in range(lcn, lcn + cnt):
                        vol_bitmap[c // 8] &= ~(1 << (c % 8))
        entries = [e for e in entries
                   if (e[3] & 2) or entry_name(e[4], e[2]) != key_name]
    else:
        while next_rec in used_records:
            next_rec += 1
        if next_rec >= len(mft_bitmap) * 8:
            raise SystemExit('MFT bitmap too small')
        recno = next_rec
        used_records.add(recno)
        mft_bitmap[recno // 8] |= 1 << (recno % 8)
        existing_names.add(key_name)
        existing_rec[key_name] = recno

    if len(data) <= 512:
        data_attr = make_attr_resident(0x80, data, attr_id=2)
        alloc_size = len(data)
    else:
        nclusters = (len(data) + cluster - 1) // cluster
        lcns, runs = alloc_clusters(nclusters)
        alloc_size = nclusters * cluster
        pos = 0
        for lcn, cnt in runs:
            chunk = data[pos:pos + cnt * cluster]
            if len(chunk) < cnt * cluster:
                chunk += b'\0' * (cnt * cluster - len(chunk))
            write_at(lcn * cluster, chunk)
            pos += cnt * cluster
        data_attr = make_attr_nonresident(0x80, len(data), alloc_size, runs, attr_id=2)
        print(f'  {name}: {len(data)} bytes -> clusters {lcns[0]}..{lcns[-1]} ({len(runs)} run(s))')

    rec = make_record(recno, 5, name, data_attr, alloc_size, len(data))
    write_mft(recno, rec)
    print(f'wrote MFT record {recno} for {name}')

    key = file_name_attr(5, name, 0, alloc_size, len(data))
    fref = (1 << 48) | recno
    entry = bytearray(16 + len(key))
    struct.pack_into('<Q', entry, 0, fref)
    struct.pack_into('<H', entry, 8, len(entry))
    struct.pack_into('<H', entry, 10, len(key))
    struct.pack_into('<H', entry, 12, 0)
    entry[16:16 + len(key)] = key
    new_entries.append((name, bytes(entry)))

if new_entries:
    # Rebuild the INDX entries: existing non-END + new, sorted, then END.
    existing = [e for e in entries if not (e[3] & 2)]
    all_entries = []
    for e in existing:
        key = e[4][16:16 + e[2]]
        nm = key[66:66 + key[64] * 2].decode('utf-16le', 'replace')
        all_entries.append((nm, e[4]))
    all_entries += new_entries
    all_entries.sort(key=lambda x: x[0].upper())
    payload = b''.join(e for _, e in all_entries)
    end_entry = bytearray(16)
    struct.pack_into('<Q', end_entry, 0, 0)
    struct.pack_into('<H', end_entry, 8, 16)
    struct.pack_into('<H', end_entry, 10, 0)
    struct.pack_into('<H', end_entry, 12, 2)
    payload += bytes(end_entry)
    new_index_len = entries_off + len(payload)
    if new_index_len > len(blk) - 24:
        raise SystemExit('index block is full')
    start = hdr + entries_off
    blk[start:start + len(payload)] = payload
    blk[start + len(payload):hdr + index_len] = b'\0' * (index_len - len(payload))
    struct.pack_into('<I', blk, hdr + 4, new_index_len)
    struct.pack_into('<I', blk, hdr + 8, idx_rec_size - 24)
    blk = apply_fixup(bytes(blk))
    idx_data[:idx_rec_size] = blk
    write_attr_data(idx_alloc, idx_data)

    # Persist the MFT bitmap.
    write_attr_data(bitmap_attr, bytes(mft_bitmap))

    # Persist the cluster bitmap.
    write_attr_data(vol_bitmap_attr, bytes(vol_bitmap))

f.close()
print('done')
