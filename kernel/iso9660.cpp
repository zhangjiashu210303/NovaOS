#include "iso9660.h"
#include "blockdev.h"
#include "serial.h"

// Minimal ISO9660 reader.  ATAPI sector size is 2048 bytes.  We locate the
// Primary Volume Descriptor (sector 16), read the root directory record, then
// enumerate/read files from the root directory.

static u32 rd32le(const u8* p) { return (u32)p[0] | ((u32)p[1]<<8) | ((u32)p[2]<<16) | ((u32)p[3]<<24); }

bool IsoMount(IsoVolume* v, int bd)
{
    memset(v, 0, sizeof(*v));
    v->bd = bd;
    // Search sectors 16..23 for a PVD (type 1, "CD001").
    for (u64 s = 16; s < 24; ++s) {
        u8 buf[2048];
        if (!BdRead(bd, s, 1, buf)) continue;
        if (buf[0] != 1 || memcmp(buf + 1, "CD001", 5) != 0) continue;
        // Root directory record at offset 156.
        const u8* r = buf + 156;
        v->rootExtent = rd32le(r + 2);
        v->rootSize = rd32le(r + 10);
        v->mounted = 1;
        serial_printf("ISO9660: mounted bd=%d rootExtent=%u rootSize=%u\n",
                      bd, (u32)v->rootExtent, v->rootSize);
        return true;
    }
    return false;
}

void IsoVolumeId(IsoVolume* v, char* out, usize cap)
{
    if (!out || !cap) return;
    out[0] = 0;
    if (!v->mounted) return;
    u8 buf[2048];
    if (!BdRead(v->bd, 16, 1, buf)) return;
    // Volume identifier at offset 40, 32 bytes, space-padded.
    usize n = 0;
    for (usize i = 40; i < 72 && n + 1 < cap; ++i) {
        char c = (char)buf[i];
        if (c == ' ' || c == 0) break;
        out[n++] = c;
    }
    out[n] = 0;
}

// Iterate root directory records, invoking a callback.  Kept simple with a
// fixed buffer for the root directory (typical CDs: a few sectors).
struct DirIter { IsoEntry* out; int max; int count; const char* find; usize foundSize; u32 foundExtent; };

static void parse_records(IsoVolume* v, const u8* data, u32 size, DirIter* it)
{
    u32 pos = 0;
    while (pos + 34 <= size) {
        const u8* r = data + pos;
        u8 len = r[0];
        if (len == 0) {
            // Move to next sector boundary.
            pos = (pos / 2048 + 1) * 2048;
            continue;
        }
        u32 extent = rd32le(r + 2);
        u32 dsize = rd32le(r + 10);
        u8 namelen = r[32];
        bool isDir = (r[25] & 0x02) != 0;
        char name[65];
        usize n = 0;
        for (usize i = 0; i < namelen && n < 64; ++i) {
            char c = (char)r[33 + i];
            // Strip version suffix ";1".
            if (c == ';') break;
            if (c == '.') c = '.';
            name[n++] = c;
        }
        name[n] = 0;
        // Skip "." and ".." pseudo entries.
        if (!(n == 1 && name[0] == 0) && !(n == 1 && name[0] == 1)) {
            if (it->find) {
                // Case-insensitive compare, ignoring trailing spaces.
                bool eq = true;
                usize a = 0;
                for (; name[a] && it->find[a]; ++a) {
                    char x = name[a], y = it->find[a];
                    if (x >= 'a' && x <= 'z') x -= 32;
                    if (y >= 'a' && y <= 'z') y -= 32;
                    if (x != y) { eq = false; break; }
                }
                if (eq && !name[a] && !it->find[a]) {
                    it->foundExtent = extent;
                    it->foundSize = dsize;
                }
            } else if (it->out && it->count < it->max) {
                strncpy(it->out[it->count].name, name, 63);
                it->out[it->count].name[63] = 0;
                it->out[it->count].size = dsize;
                it->out[it->count].isDir = isDir ? 1 : 0;
                ++it->count;
            }
        }
        pos += len;
    }
}

int IsoList(IsoVolume* v, IsoEntry* out, int max)
{
    if (!v->mounted) return 0;
    u32 sectors = (v->rootSize + 2047) / 2048;
    if (sectors > 64) sectors = 64;
    u8* buf = new u8[sectors * 2048];
    if (!BdRead(v->bd, v->rootExtent, sectors, buf)) { delete[] buf; return 0; }
    DirIter it; memset(&it, 0, sizeof(it));
    it.out = out; it.max = max;
    parse_records(v, buf, v->rootSize, &it);
    delete[] buf;
    return it.count;
}

usize IsoReadFile(IsoVolume* v, const char* name, void* out, usize cap)
{
    if (!v->mounted || !name) return 0;
    u32 sectors = (v->rootSize + 2047) / 2048;
    if (sectors > 64) sectors = 64;
    u8* buf = new u8[sectors * 2048];
    if (!BdRead(v->bd, v->rootExtent, sectors, buf)) { delete[] buf; return 0; }
    DirIter it; memset(&it, 0, sizeof(it));
    it.find = name;
    parse_records(v, buf, v->rootSize, &it);
    delete[] buf;
    if (!it.foundExtent) return 0;

    usize want = it.foundSize < cap ? it.foundSize : cap;
    u32 nsect = (u32)((want + 2047) / 2048);
    u8* fbuf = new u8[nsect * 2048];
    if (!BdRead(v->bd, it.foundExtent, nsect, fbuf)) { delete[] fbuf; return 0; }
    memcpy(out, fbuf, want);
    delete[] fbuf;
    return want;
}

usize IsoFileSize(IsoVolume* v, const char* name)
{
    if (!v->mounted || !name) return 0;
    u32 sectors = (v->rootSize + 2047) / 2048;
    if (sectors > 64) sectors = 64;
    u8* buf = new u8[sectors * 2048];
    if (!BdRead(v->bd, v->rootExtent, sectors, buf)) { delete[] buf; return 0; }
    DirIter it; memset(&it, 0, sizeof(it));
    it.find = name;
    parse_records(v, buf, v->rootSize, &it);
    delete[] buf;
    return it.foundSize;
}
