#include "ntfs.h"
#include "ata.h"
#include "format.h"
#include "serial.h"

struct Run {
    u64 lcn;
    u64 count;
};

struct AttrRef {
    const u8* bytes;   // attribute header
    u32 type;
    bool nonres;
    u32 valueSize;
    u16 valueOff;
};

static char upper_ascii(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static bool name_eq_ci(const char* a, const char* b)
{
    while (*a && *b) {
        if (upper_ascii(*a) != upper_ascii(*b))
            return false;
        ++a;
        ++b;
    }
    return *a == 0 && *b == 0;
}

static bool g_ready = false;
static u16 g_bps = 512;
static u32 g_cluster = 4096;
static u32 g_spc = 8;
static u32 g_mftRec = 1024;
static u32 g_idxRec = 4096;
static u64 g_totalSectors = 0;
static u64 g_mftLcn = 0;
static u64 g_serial = 0;
static Run g_mftRuns[32];
static int g_mftRunCount = 0;

alignas(16) static u8 g_raw[8192];
alignas(16) static u8 g_scratch[8192];
alignas(16) static u8 g_record[8192];
alignas(16) static u8 g_io[16384];      // sector bounce buffer, never aliased

static u16 rd16(const u8* p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 rd32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 rd64(const u8* p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }

static u64 read_le(const u8* p, int n)
{
    u64 v = 0;
    for (int i = 0; i < n; ++i)
        v |= (u64)p[i] << (8 * i);
    return v;
}

static i64 read_le_signed(const u8* p, int n)
{
    u64 v = read_le(p, n);
    if (n < 8 && (p[n - 1] & 0x80))
        v |= ~0ULL << (8 * n);
    return (i64)v;
}

static bool read_bytes(u64 offset, u8* dst, usize size)
{
    u64 lba = offset / g_bps;
    usize skip = (usize)(offset % g_bps);
    u32 sectors = (u32)((skip + size + g_bps - 1) / g_bps);
    if (!sectors || sectors > 32)
        return false;
    if (!AtaReadSectors(lba, sectors, g_io))
        return false;
    memcpy(dst, g_io + skip, size);
    return true;
}

static void apply_fixup(u8* rec)
{
    u16 usaOff = rd16(rec + 4);
    u16 usaCnt = rd16(rec + 6);
    if (!usaCnt || usaCnt > 32)
        return;
    for (u16 i = 1; i < usaCnt; ++i) {
        usize tail = (usize)i * 512 - 2;
        if (tail + 2 > sizeof(g_record))
            break;
        u16 oldTail = rd16(rec + tail);
        u16 fromUsa = rd16(rec + usaOff + i * 2);
        rec[tail] = (u8)fromUsa;
        rec[tail + 1] = (u8)(fromUsa >> 8);
        rec[usaOff + i * 2] = (u8)oldTail;
        rec[usaOff + i * 2 + 1] = (u8)(oldTail >> 8);
    }
}

static int decode_runs(const u8* attr, u16 runOff, Run* out, int max)
{
    const u8* p = attr + runOff;
    i64 lcn = 0;
    int n = 0;
    while (*p && n < max) {
        u8 h = *p++;
        int lenBytes = h & 0x0F;
        int offBytes = h >> 4;
        if (!lenBytes)
            break;
        u64 len = read_le(p, lenBytes);
        p += lenBytes;
        if (offBytes) {
            lcn += read_le_signed(p, offBytes);
            p += offBytes;
        }
        out[n].lcn = offBytes ? (u64)lcn : ~0ULL;
        out[n].count = len;
        ++n;
    }
    return n;
}

static bool find_attr(const u8* rec, u32 type, AttrRef* out)
{
    usize limit = g_mftRec < sizeof(g_record) ? g_mftRec : sizeof(g_record);
    u16 off = rd16(rec + 20);
    if (off >= limit)
        return false;
    usize p = off;
    while (p + 16 <= limit) {
        u32 t = rd32(rec + p);
        u32 len = rd32(rec + p + 4);
        if (t == 0xFFFFFFFF || len == 0 || len > limit - p)
            return false;
        if (t == type) {
            out->bytes = rec + p;
            out->type = t;
            out->nonres = rec[p + 8] != 0;
            out->valueOff = rd16(rec + p + 20);
            out->valueSize = out->nonres ? (u32)rd64(rec + p + 48) : rd32(rec + p + 16);
            return true;
        }
        p += len;
    }
    return false;
}

static bool read_run_data(const u8* attr, u16 runOff, u8* dst, usize cap, usize* outSize)
{
    Run runs[32];
    int n = decode_runs(attr, runOff, runs, 32);
    usize pos = 0;
    u64 declared = (u64)rd64(attr + 48);
    if (declared < cap)
        cap = (usize)declared;
    for (int i = 0; i < n && pos < cap; ++i) {
        u64 bytes = runs[i].count * (u64)g_cluster;
        u64 offset = runs[i].lcn == ~0ULL ? 0 : runs[i].lcn * (u64)g_cluster;
        u64 take = bytes;
        if (take > cap - pos)
            take = cap - pos;
        if (runs[i].lcn == ~0ULL) {
            memset(dst + pos, 0, (usize)take);
        } else {
            usize done = 0;
            while (done < (usize)take) {
                usize chunk = (usize)take - done;
                if (chunk > sizeof(g_io))
                    chunk = sizeof(g_io);
                if (!read_bytes(offset + done, dst + pos + done, chunk))
                    return false;
                done += chunk;
            }
        }
        pos += (usize)take;
    }
    *outSize = pos;
    return true;
}

static bool attr_data(const u8* rec, const AttrRef& a, u8* dst, usize cap, usize* outSize)
{
    if (!a.nonres) {
        usize n = a.valueSize < cap ? a.valueSize : cap;
        memcpy(dst, a.bytes + a.valueOff, n);
        *outSize = n;
        return true;
    }
    return read_run_data(a.bytes, rd16(a.bytes + 32), dst, cap, outSize);
}

static bool read_mft(u64 recno, u8* out)
{
    if (!g_mftRunCount)
        return false;
    u64 vcn = recno * (u64)g_mftRec / g_cluster;
    u64 within = recno * (u64)g_mftRec % g_cluster;
    u64 lcn = ~0ULL;
    u64 vcnBase = 0;
    for (int i = 0; i < g_mftRunCount; ++i) {
        u64 count = g_mftRuns[i].count;
        if (vcn >= vcnBase && vcn < vcnBase + count) {
            if (g_mftRuns[i].lcn != ~0ULL)
                lcn = g_mftRuns[i].lcn + (vcn - vcnBase);
            break;
        }
        vcnBase += count;
    }
    if (lcn == ~0ULL)
        return false;
    if (!read_bytes(lcn * g_cluster, g_scratch, g_cluster))
        return false;
    memcpy(out, g_scratch + within, g_mftRec);
    apply_fixup(out);
    return memcmp(out, "FILE", 4) == 0;
}

static void utf16_to_ascii(const u8* p, int chars, char* out, usize cap)
{
    usize n = 0;
    for (int i = 0; i < chars && n + 1 < cap; ++i) {
        u16 c = rd16(p + i * 2);
        out[n++] = (c && c < 128) ? (char)c : '?';
    }
    out[n] = 0;
}

static bool record_name(const u8* rec, char* out, usize cap)
{
    AttrRef a;
    if (!find_attr(rec, 0x30, &a) || a.nonres)
        return false;
    const u8* v = a.bytes + a.valueOff;
    int nameLen = v[64];
    if (!nameLen || nameLen > 64)
        return false;
    utf16_to_ascii(v + 66, nameLen, out, cap);
    return true;
}

static u64 record_size(const u8* rec)
{
    AttrRef a;
    if (find_attr(rec, 0x80, &a))
        return (u64)a.valueSize;
    return 0;
}

// Enumerate entries in root directory index; returns number of records found.
static int enumerate(u64* recnos, char (*names)[64], u64* sizes, int max)
{
    int count = 0;
    if (!read_mft(5, g_record))
        return 0;

    // Resident $INDEX_ROOT first.  The attribute value begins with the
    // INDEX_ROOT header: type, collation, block size, cluster count, then the
    // INDEX_HEADER at offset 16 (entries offset, total size, ...).
    AttrRef root;
    if (find_attr(g_record, 0x90, &root) && !root.nonres) {
        const u8* v = root.bytes + root.valueOff;
        u32 entriesOff = rd32(v + 16);
        u32 indexLen = rd32(v + 20);
        usize p = 16 + entriesOff;
        usize end = 16 + indexLen;
        if (end > root.valueSize)
            end = root.valueSize;
        serial_printf("NTFS: idxroot valsz=%u off=%u len=%u\n", (u32)root.valueSize, entriesOff, indexLen);
        while (p + 16 <= end && count < max) {
            u64 fref = rd64(v + p);
            u16 elen = rd16(v + p + 8);
            u16 klen = rd16(v + p + 10);
            u16 flags = rd16(v + p + 12);
            if (!elen || (flags & 2))
                break;
            if (klen >= 66) {
                u64 recno = fref & 0xFFFFFFFFFFFFULL;
                if (read_mft(recno, g_raw)) {
                    char name[64];
                    if (record_name(g_raw, name, sizeof(name)) && name[0] != '$' &&
                        strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
                        recnos[count] = recno;
                        strcpy(names[count], name);
                        sizes[count] = record_size(g_raw);
                        ++count;
                    }
                }
            }
            p += elen;
        }
    }

    // Non-resident $INDEX_ALLOCATION ($I30) holds the bulk of the directory.
    AttrRef alloc;
    if (find_attr(g_record, 0xA0, &alloc) && alloc.nonres) {
        usize bytesRead = 0;
        if (attr_data(g_record, alloc, g_raw, sizeof(g_raw), &bytesRead)) {
            serial_printf("NTFS: idxalloc bytes=%u first=%c%c%c%c\n", (u32)bytesRead,
                          g_raw[0] ? g_raw[0] : '?', g_raw[1] ? g_raw[1] : '?',
                          g_raw[2] ? g_raw[2] : '?', g_raw[3] ? g_raw[3] : '?');
            for (usize block = 0; block + g_idxRec <= bytesRead; block += g_idxRec) {
                u8* idx = g_raw + block;
                if (memcmp(idx, "INDX", 4))
                    continue;
                // INDX fixups: apply before parsing.
                u16 usaOff = rd16(idx + 4);
                u16 usaCnt = rd16(idx + 6);
                for (u16 i = 1; i < usaCnt && i * 512 <= g_idxRec; ++i) {
                    usize tail = (usize)i * 512 - 2;
                    u16 tmp = rd16(idx + tail);
                    u16 from = rd16(idx + usaOff + i * 2);
                    idx[tail] = (u8)from;
                    idx[tail + 1] = (u8)(from >> 8);
                    idx[usaOff + i * 2] = (u8)tmp;
                    idx[usaOff + i * 2 + 1] = (u8)(tmp >> 8);
                }
                u32 entriesOff = rd32(idx + 24);
                u32 indexLen = rd32(idx + 28);
                usize p = 24 + entriesOff;
                usize end = 24 + indexLen;
                serial_printf("NTFS: INDX off=%u len=%u\n", entriesOff, indexLen);
                while (p + 16 <= end && count < max) {
                    u64 fref = rd64(idx + p);
                    u16 elen = rd16(idx + p + 8);
                    u16 klen = rd16(idx + p + 10);
                    u16 flags = rd16(idx + p + 12);
                    if (!elen || (flags & 2))
                        break;
                    if (klen >= 66) {
                        u64 recno = fref & 0xFFFFFFFFFFFFULL;
                        if (read_mft(recno, g_record)) {
                            char name[64];
                            if (record_name(g_record, name, sizeof(name)) && name[0] != '$' &&
                                strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
                                bool dup = false;
                                for (int j = 0; j < count; ++j)
                                    if (strcmp(names[j], name) == 0)
                                        dup = true;
                                if (!dup) {
                                    recnos[count] = recno;
                                    strcpy(names[count], name);
                                    sizes[count] = record_size(g_record);
                                    ++count;
                                }
                            }
                        }
                    }
                    p += elen;
                }
            }
        }
    }
    return count;
}

bool NtfsInit()
{
    g_ready = false;
    u8 bootsector[512];
    bool readOk = AtaReadSectors(0, 1, bootsector);
    serial_printf("NTFS: LBA0 read=%d sig=%02X%02X%02X%02X '%c%c%c%c'\n", (u32)readOk,
                  bootsector[0], bootsector[1], bootsector[2], bootsector[3],
                  bootsector[0] ? bootsector[0] : '?', bootsector[1] ? bootsector[1] : '?',
                  bootsector[2] ? bootsector[2] : '?', bootsector[3] ? bootsector[3] : '?');
    if (!readOk || memcmp(bootsector + 3, "NTFS", 4)) {
        serial_printf("NTFS: no NTFS signature\n");
        return false;
    }
    g_bps = rd16(bootsector + 11);
    i8 spcSigned = (i8)bootsector[13];
    g_spc = spcSigned > 0 ? (u32)spcSigned : (u32)(1 << -spcSigned);
    g_cluster = g_bps * g_spc;
    g_totalSectors = rd64(bootsector + 0x28);
    g_mftLcn = rd64(bootsector + 0x30);
    i8 cpr = (i8)bootsector[0x40];
    i8 cpi = (i8)bootsector[0x44];
    g_mftRec = cpr < 0 ? (u32)(1 << -cpr) : (u32)cpr * g_cluster;
    g_idxRec = cpi < 0 ? (u32)(1 << -cpi) : (u32)cpi * g_cluster;
    g_serial = rd64(bootsector + 0x48);
    if (g_mftRec > sizeof(g_record)) {
        serial_printf("NTFS: record too large\n");
        return false;
    }

    if (!read_bytes(g_mftLcn * g_cluster, g_record, g_mftRec) ||
        memcmp(g_record, "FILE", 4)) {
        serial_printf("NTFS: cannot read $MFT\n");
        return false;
    }
    apply_fixup(g_record);
    AttrRef data;
    if (!find_attr(g_record, 0x80, &data) || !data.nonres) {
        serial_printf("NTFS: $MFT has no run list\n");
        return false;
    }
    g_mftRunCount = decode_runs(data.bytes, rd16(data.bytes + 32), g_mftRuns, 32);
    g_ready = g_mftRunCount > 0;
    serial_printf("NTFS: ready bps=%u spc=%u mft=%u runs=%d vol=%lluMB\n",
                  (u32)g_bps, g_spc, g_mftRec, g_mftRunCount,
                  (unsigned long long)(g_totalSectors * g_bps / (1024 * 1024)));
    return g_ready;
}

bool NtfsReady() { return g_ready; }

void NtfsInfo(char* out, usize cap)
{
    format(out, cap,
           "Volume    : NovaOS NTFS\n"
           "Sectors   : %llu\n"
           "Bytes/sect: %u\n"
           "Cluster   : %u bytes (%u sectors)\n"
           "MFT record: %u bytes @ LCN %llu\n"
           "MFT runs  : %d\n"
           "Serial    : %016llX\n",
           (unsigned long long)g_totalSectors, (u32)g_bps, g_cluster, g_spc,
           g_mftRec, (unsigned long long)g_mftLcn, g_mftRunCount,
           (unsigned long long)g_serial);
}

void NtfsList(char* out, usize cap)
{
    out[0] = 0;
    if (!g_ready) {
        strcpy(out, "NTFS not ready\n");
        return;
    }
    u64 recnos[32];
    char names[32][64];
    u64 sizes[32];
    int n = enumerate(recnos, names, sizes, 32);
    char line[128];
    for (int i = 0; i < n; ++i) {
        format(line, sizeof(line), "%-24s %10llu bytes\n", names[i],
               (unsigned long long)sizes[i]);
        usize len = strlen(line), pos = strlen(out);
        if (pos + len + 1 >= cap)
            break;
        memcpy(out + pos, line, len);
        out[pos + len] = 0;
    }
    if (!n)
        strcpy(out, "(no files)\n");
}

int NtfsRootSnapshot(char (*names)[64], u64* sizes, int max)
{
    u64 recnos[128];
    if (max > 128)
        max = 128;
    return enumerate(recnos, names, sizes, max);
}

usize NtfsReadFile(const char* name, char* out, usize cap)
{
    if (!g_ready || !name)
        return 0;
    u64 recnos[32];
    char names[32][64];
    u64 sizes[32];
    int n = enumerate(recnos, names, sizes, 32);
    for (int i = 0; i < n; ++i) {
        if (!name_eq_ci(names[i], name))
            continue;
        if (!read_mft(recnos[i], g_record))
            return 0;
        AttrRef data;
        if (!find_attr(g_record, 0x80, &data))
            return 0;
        usize got = 0;
        if (!attr_data(g_record, data, (u8*)out, cap - 1, &got))
            return 0;
        out[got] = 0;
        return got;
    }
    out[0] = 0;
    return 0;
}

usize NtfsFileSize(const char* name)
{
    if (!g_ready || !name)
        return 0;
    u64 recnos[32];
    char names[32][64];
    u64 sizes[32];
    int n = enumerate(recnos, names, sizes, 32);
    for (int i = 0; i < n; ++i)
        if (name_eq_ci(names[i], name))
            return (usize)sizes[i];
    return 0;
}
