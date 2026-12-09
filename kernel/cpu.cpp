// ---------------------------------------------------------------------------
// CPU topology and cache hierarchy, straight from CPUID.
//
// Nothing here is table-driven: the core counts come from leaf 0xB / 0x1F
// (topology enumeration) and the caches come from leaf 4 or 0x8000001D
// (deterministic cache parameters), with 0x80000005/6 as the legacy fallback.
// This is the data the scheduler and the parallel runtime size their work
// partitions with, so it has to reflect the machine we are actually on.
// ---------------------------------------------------------------------------
#include "cpu.h"
#include "format.h"

static char g_vendor[16];
static char g_brand[64];
static int  g_family = 6, g_model = 0, g_stepping = 0;
static int  g_logical = 1;
static int  g_physical = 1;
static u32  g_line = 64;
static CpuCache g_caches[8];
static int  g_ncaches = 0;
static bool g_probed = false;

static void cpuid(u32 leaf, u32 sub, u32* a, u32* b, u32* c, u32* d)
{
    CpuIdResult r;
    cpuid_ex(leaf, sub, &r);
    if (a) *a = r.eax;
    if (b) *b = r.ebx;
    if (c) *c = r.ecx;
    if (d) *d = r.edx;
}

static void put_str(char* out, usize cap, usize at, const char* s)
{
    usize i = 0;
    while (s[i] && at + i + 1 < cap) {
        out[at + i] = s[i];
        ++i;
    }
    out[at + i] = 0;
}

static usize append_kb(char* out, usize cap, usize at, u32 kb)
{
    char tmp[24];
    if (kb >= 1024)
        format(tmp, sizeof(tmp), "%uM", kb / 1024);
    else
        format(tmp, sizeof(tmp), "%uK", kb);
    put_str(out, cap, at, tmp);
    usize n = 0;
    while (out[at + n])
        ++n;
    return at + n;
}

static void probe_caches()
{
    u32 maxBasic = 0, maxExt = 0;
    cpuid(0, 0, &maxBasic, nullptr, nullptr, nullptr);
    cpuid(0x80000000u, 0, &maxExt, nullptr, nullptr, nullptr);

    // Intel uses leaf 4; AMD only implements 0x8000001D.
    u32 leaf = 0;
    if (maxBasic >= 4) {
        u32 a, b, c, d;
        cpuid(4, 0, &a, &b, &c, &d);
        if ((a & 0x1F) != 0)
            leaf = 4;
    }
    if (!leaf && maxExt >= 0x8000001Du) {
        u32 a, b, c, d;
        cpuid(0x8000001Du, 0, &a, &b, &c, &d);
        if ((a & 0x1F) != 0)
            leaf = 0x8000001Du;
    }

    if (leaf) {
        for (u32 sub = 0; sub < 8; ++sub) {
            u32 a, b, c, d;
            cpuid(leaf, sub, &a, &b, &c, &d);
            u32 type = a & 0x1F;
            if (type == 0)
                break;
            CpuCache& cc = g_caches[g_ncaches];
            cc.level = (u8)((a >> 5) & 7);
            cc.kind = (u8)(type == 1 ? 1 : type == 2 ? 2 : 3);
            cc.sharedBy = (u16)(((a >> 14) & 0xFFF) + 1);
            cc.lineSize = (u16)((b & 0xFFF) + 1);
            u32 parts = ((b >> 12) & 0x3FF) + 1;
            // Ways is encoded as "count - 1".  EAX[9] marks a fully
            // associative cache, but some parts set that flag on the last
            // level while still reporting a real associativity; only treat the
            // cache as fully associative when the way field is empty, which is
            // the case the flag is actually meant to cover.
            u32 waysField = (b >> 22) & 0x3FF;
            bool fully = ((a >> 9) & 1) != 0 && waysField == 0;
            u32 ways = fully ? 0u : waysField + 1;     // 0 => fully associative
            cc.ways = (u16)(ways > 0xFFFF ? 0xFFFF : ways);
            u32 sets = c + 1;
            u32 perWay = parts * cc.lineSize * sets;   // bytes in a single way
            u64 bytes = (u64)perWay * (ways ? ways : 1);
            cc.sizeKB = (u32)(bytes / 1024);
            if (cc.lineSize > g_line)
                g_line = cc.lineSize;
            if (cc.level == 1 && cc.kind == 1)
                g_line = cc.lineSize;
            ++g_ncaches;
            if (g_ncaches >= 8)
                break;
        }
    }

    if (g_ncaches == 0 && maxExt >= 0x80000006u) {
        u32 a, b, c, d;
        cpuid(0x80000005u, 0, &a, &b, &c, &d);
        if (((c >> 24) & 0xFF) != 0) {
            g_caches[0] = { 1, 1, (u16)(c & 0xFF), (u16)((c >> 12) & 0xFF), 1,
                            (u32)((c >> 24) & 0xFF) };
            g_ncaches = 1;
        }
        cpuid(0x80000006u, 0, &a, &b, &c, &d);
        u32 l2kb = (c >> 16) & 0xFFFF;
        if (l2kb) {
            g_caches[g_ncaches++] = { 2, 3, (u16)((c >> 0) & 0xFF), 0, 1, l2kb };
        }
        u32 l3kb = (d >> 18) & 0x3FFF;
        if (l3kb) {
            g_caches[g_ncaches++] = { 3, 3, (u16)((d >> 0) & 0xFF), 0, 1,
                                      l3kb * 512 };
        }
    }
}

static void probe_topology()
{
    u32 maxBasic = 0;
    cpuid(0, 0, &maxBasic, nullptr, nullptr, nullptr);

    u32 a, b, c, d;
    cpuid(1, 0, &a, &b, &c, &d);
    u32 base = (a >> 8) & 0xF;          // family
    u32 extFamily = (a >> 20) & 0xFF;
    u32 extModel = (a >> 16) & 0xF;
    g_stepping = (int)(a & 0xF);
    g_model = (int)(((a >> 4) & 0xF) | (base == 6 || base == 0xF ? (extModel << 4) : 0));
    g_family = (int)(base == 0xF ? base + extFamily : base);
    g_logical = (int)((b >> 16) & 0xFF);
    if (g_logical <= 0)
        g_logical = 1;

    // Leaf 0xB (or 0x1F on newer parts) enumerates SMT and core levels.
    u32 topoLeaf = 0;
    if (maxBasic >= 0x1F) {
        cpuid(0x1F, 0, &a, &b, &c, &d);
        if (b != 0)
            topoLeaf = 0x1F;
    }
    if (!topoLeaf && maxBasic >= 0xB) {
        cpuid(0xB, 0, &a, &b, &c, &d);
        if (b != 0)
            topoLeaf = 0xB;
    }
    if (topoLeaf) {
        u32 smt = 0, cores = 0;
        cpuid(topoLeaf, 0, &a, &b, &c, &d);
        smt = (b >> 16) & 0xFF;
        for (u32 sub = 1; sub < 4; ++sub) {
            cpuid(topoLeaf, sub, &a, &b, &c, &d);
            u32 levelType = (c >> 8) & 0xFF;
            u32 count = (b >> 16) & 0xFF;
            if (levelType == 2) {
                cores = count;
                break;
            }
            if (b == 0)
                break;
        }
        if (smt)
            g_logical = (int)smt;
        if (cores)
            g_physical = (int)cores;
        else
            g_physical = g_logical;
    } else {
        // Pre-topology parts: core count lives in leaf 4's EAX[31:26].
        g_physical = g_logical;
        if (maxBasic >= 4) {
            cpuid(4, 0, &a, &b, &c, &d);
            u32 cores = ((a >> 26) & 0x3F) + 1;
            if (a & 0x1F)
                g_physical = (int)cores;
        }
    }
    if (g_physical <= 0)
        g_physical = 1;
}

void CpuProbe()
{
    if (g_probed)
        return;
    g_probed = true;

    u32 maxBasic = 0;
    cpuid(0, 0, &maxBasic, nullptr, nullptr, nullptr);
    CpuIdResult r;
    cpuid_ex(0, 0, &r);
    const char* v = (const char*)&r.ebx;
    for (int i = 0; i < 4; ++i) g_vendor[i] = v[i];
    v = (const char*)&r.edx;
    for (int i = 0; i < 4; ++i) g_vendor[4 + i] = v[i];
    v = (const char*)&r.ecx;
    for (int i = 0; i < 4; ++i) g_vendor[8 + i] = v[i];
    g_vendor[12] = 0;

    u32 maxExt = 0;
    cpuid(0x80000000u, 0, &maxExt, nullptr, nullptr, nullptr);
    if (maxExt >= 0x80000004u) {
        char* p = g_brand;
        for (u32 leaf = 0x80000002u; leaf <= 0x80000004u; ++leaf) {
            cpuid_ex(leaf, 0, &r);
            u32 w[4] = { r.eax, r.ebx, r.ecx, r.edx };
            for (int k = 0; k < 4; ++k)
                for (int b = 0; b < 4; ++b)
                    *p++ = (char)((w[k] >> (8 * b)) & 0xFF);
        }
        *p = 0;
        // Trim the leading spaces Intel pads the brand string with.
        char* s = g_brand;
        while (*s == ' ') ++s;
        if (s != g_brand) {
            char* q = g_brand;
            while (*s) *q++ = *s++;
            *q = 0;
        }
    } else {
        format(g_brand, sizeof(g_brand), "%s", g_vendor);
    }

    probe_topology();
    probe_caches();
}

const char* CpuVendor() { return g_vendor; }
const char* CpuBrand()  { return g_brand; }
int CpuFamily()   { return g_family; }
int CpuModel()    { return g_model; }
int CpuStepping() { return g_stepping; }
int CpuLogicalCount()  { return g_logical; }
int CpuPhysicalCount() { return g_physical; }
u32 CpuCacheLineSize() { return g_line ? g_line : 64; }

int CpuCacheCount() { return g_ncaches; }

const CpuCache* CpuCacheAt(int index)
{
    if (index < 0 || index >= g_ncaches)
        return nullptr;
    return &g_caches[index];
}

u32 CpuCacheSizeKB(int level, int kind)
{
    for (int i = 0; i < g_ncaches; ++i)
        if (g_caches[i].level == level && (kind == 0 || g_caches[i].kind == kind))
            return g_caches[i].sizeKB;
    return 0;
}

void CpuSummary(char* out, usize cap)
{
    if (!out || cap < 8)
        return;
    format(out, cap, "%dC/%dT", g_physical, g_logical);
    usize at = 0;
    while (out[at]) ++at;
    static const char* tag[3] = { "", "L1D ", "L2 " };
    for (int level = 1; level <= 2; ++level) {
        u32 kb = CpuCacheSizeKB(level, 1);
        if (!kb)
            continue;
        put_str(out, cap, at, "  ");
        at += 2;
        put_str(out, cap, at, tag[level]);
        at += (level == 1 ? 4 : 3);
        at = append_kb(out, cap, at, kb);
        put_str(out, cap, at, "/");
        at += 1;
        format(out + at, cap - at, "%uB", CpuCacheLineSize());
        while (out[at]) ++at;
    }
    u32 l3 = CpuCacheSizeKB(3, 0);
    if (l3) {
        put_str(out, cap, at, "  L3 ");
        at += 5;
        at = append_kb(out, cap, at, l3);
        put_str(out, cap, at, "/");
        at += 1;
        format(out + at, cap - at, "%uB", CpuCacheLineSize());
    }
}
