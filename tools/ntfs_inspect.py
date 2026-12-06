import struct, sys, os

path = sys.argv[1] if len(sys.argv) > 1 else 'disk/sample-ntfs.raw'
f = open(path, 'rb')
bs = f.read(512)
assert bs[3:11] == b'NTFS    ', bs[3:11]
bps = struct.unpack_from('<H', bs, 0x0B)[0]
spc = bs[0x0D]
if spc and (spc & (spc - 1)) != 0:
    e = struct.unpack_from('<b', bs, 0x0D)[0]
    spc = 1 << (-e)
total = struct.unpack_from('<Q', bs, 0x28)[0]
mft_lcn = struct.unpack_from('<Q', bs, 0x30)[0]
mftmirr_lcn = struct.unpack_from('<Q', bs, 0x38)[0]
cpr = struct.unpack_from('<b', bs, 0x40)[0]
cpi = struct.unpack_from('<b', bs, 0x44)[0]
serial = struct.unpack_from('<Q', bs, 0x48)[0]
cluster = bps * spc
mft_rec_size = 1 << (-cpr) if cpr < 0 else cpr * cluster
idx_rec_size = 1 << (-cpi) if cpi < 0 else cpi * cluster
print(f'bps={bps} spc={spc} cluster={cluster} total={total} size={total*bps} mft_lcn={mft_lcn} mft_rec={mft_rec_size} idx_rec={idx_rec_size} serial={serial:#x}')

def read_at(off, n):
    f.seek(off); return f.read(n)

def fixup(rec):
    usa_off, usa_cnt = struct.unpack_from('<HH', rec, 4)
    usa = rec[usa_off:usa_off+usa_cnt*2]
    out = bytearray(rec)
    for i in range(1, usa_cnt):
        end = i*512
        if end <= len(out):
            out[end-2:end] = usa[i*2:i*2+2]
    return bytes(out)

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

def attrs(rec):
    ao = struct.unpack_from('<H', rec, 20)[0]
    p=ao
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
        attrs_list.append(a) if False else None
        p += length
    return p

def read_mft(n):
    off = mft_lcn*cluster + n*mft_rec_size
    return fixup(read_at(off, mft_rec_size))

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

root = read_mft(5)
print('root attrs:')
for a in get_attrs(root):
    print(f"  {a['type']:#x} {a['name']!r} nonres={a['nonres']} size={a.get('size')} runs={a.get('runs')}")

# parse index root
for a in get_attrs(root):
    if a['type']==0x90:
        v=a['value']
        entries_off=struct.unpack_from('<I',v,0)[0]
        index_len=struct.unpack_from('<I',v,4)[0]
        print('index root entries_off',entries_off,'len',index_len)
        p=entries_off; end=16+index_len
        while p+16 <= end:
            fref,elen,klen,flags=struct.unpack_from('<QHHH',v,p)
            if elen==0: break
            if flags & 2:
                print('  END'); break
            key=v[p+16:p+16+klen]
            nlen=key[64]; ns=key[65]
            name=key[66:66+nlen*2].decode('utf-16le','replace')
            print(f'  fref={fref:#x} flags={flags} name={name!r}')
            p += elen

# parse index allocation
for a in get_attrs(root):
    if a['type']==0xA0:
        data=read_attr_data(a)
        print('index alloc bytes',len(data),data[:4])
        # parse INDX blocks
        for boff in range(0,len(data),idx_rec_size):
            blk=data[boff:boff+idx_rec_size]
            if blk[:4] != b'INDX': continue
            blk=fixup(blk)
            hdr=24
            entries_off=struct.unpack_from('<I',blk,hdr)[0]
            index_len=struct.unpack_from('<I',blk,hdr+4)[0]
            print(' INDX vcn',struct.unpack_from('<Q',blk,16)[0],'entries_off',entries_off,'len',index_len)
            p=hdr+entries_off; end=hdr+index_len
            while p+16 <= end:
                fref,elen,klen,flags=struct.unpack_from('<QHHH',blk,p)
                if elen==0: break
                if flags & 2:
                    print('  END'); break
                key=blk[p+16:p+16+klen]
                nlen=key[64]; ns=key[65]
                name=key[66:66+nlen*2].decode('utf-16le','replace')
                print(f'  fref={fref:#x} flags={flags} name={name!r}')
                p += elen
