#include "mod.h"
#include "dll.h"
#include "format.h"
#include "serial.h"

// Module registry.  CORE entries are name-only diagnostics; DLL entries own a
// mapped PE image whose base range is used for crash attribution.
static NvaModule g_mods[NVA_MOD_MAX];
static int g_count = 0;
static bool g_ready = false;

static u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 rd32(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void copy_str(char* dst, usize cap, const char* src)
{
    usize i = 0;
    for (; src && src[i] && i + 1 < cap; ++i) dst[i] = src[i];
    dst[i] = 0;
}

// SizeOfImage from a mapped PE32+ image (0 when the image is not valid).
static u32 pe_image_size(u64 base)
{
    const u8* p = (const u8*)(usize)base;
    if (!p) return 0;
    // The mapped image always keeps headers, even if the on-disk file did not.
    if (p[0] != 'M' || p[1] != 'Z') return 0;
    u32 nt = rd32(p + 0x3C);
    if (nt > 0x100000 || rd32(p + nt) != 0x00004550) return 0;
    const u8* opt = p + nt + 24;
    if (rd16(opt) != 0x20B) return 0;      // PE32+ only
    return rd32(opt + 56);                // SizeOfImage
}

void NvaModInit()
{
    if (g_ready) return;
    memset(g_mods, 0, sizeof(g_mods));
    g_count = 0;
    g_ready = true;
}

static NvaModule* alloc_slot(const char* name, const char* path, u8 kind)
{
    if (g_count >= NVA_MOD_MAX) return nullptr;
    NvaModule& m = g_mods[g_count++];
    memset(&m, 0, sizeof(m));
    copy_str(m.name, sizeof(m.name), name);
    copy_str(m.path, sizeof(m.path), path ? path : "");
    m.kind = kind;
    m.loaded = true;
    m.healthy = true;
    return &m;
}

int NvaModRegisterCore(const char* name, u64 base, u32 size)
{
    NvaModInit();
    if (!name) return -1;
    for (int i = 0; i < g_count; ++i)
        if (strcmp(g_mods[i].name, name) == 0) return i;
    NvaModule* m = alloc_slot(name, nullptr, NVA_MOD_CORE);
    if (!m) return -1;
    m->base = base;
    m->size = size;
    return g_count - 1;
}

int NvaModLoadDll(const char* path, const char* name)
{
    NvaModInit();
    if (!path || !path[0]) return -1;

    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/') base = p + 1;
    if (!name || !name[0]) name = base;

    void* handle = DllLoad(path);
    if (!handle) {
        serial_printf("MOD: cannot load '%s'\n", path);
        return -2;
    }
    u64 initProc = (u64)(usize)DllGetProc(handle, "nova_mod_init");
    if (!initProc) {
        serial_printf("MOD: '%s' has no nova_mod_init export\n", path);
        return -3;
    }
    u64 infoProc = (u64)(usize)DllGetProc(handle, "nova_mod_info");

    NvaModule* m = alloc_slot(name, path, NVA_MOD_DLL);
    if (!m) {
        serial_printf("MOD: registry full, cannot register '%s'\n", name);
        return -1;
    }
    m->base = (u64)(usize)handle;
    m->size = pe_image_size(m->base);
    m->initProc = initProc;
    m->infoProc = infoProc;

    typedef int (*ModInitFn)(void*);
    int rc = ((ModInitFn)(usize)initProc)(nullptr);
    if (rc != 0) {
        m->healthy = false;
        serial_printf("MOD: '%s' nova_mod_init failed (%d)\n", name, rc);
        return g_count - 1;
    }

    serial_printf("MOD: DLL %s base=%p size=%u KB init=ok\n",
                  name, (void*)m->base, m->size / 1024);
    return g_count - 1;
}

NvaModule* NvaModFindAddr(u64 addr)
{
    if (!addr) return nullptr;
    for (int i = 0; i < g_count; ++i) {
        NvaModule& m = g_mods[i];
        if (m.kind != NVA_MOD_DLL || !m.loaded || !m.base || !m.size) continue;
        if (addr >= m.base && addr < m.base + m.size) return &m;
    }
    return nullptr;
}

NvaModule* NvaModFindName(const char* name)
{
    if (!name) return nullptr;
    for (int i = 0; i < g_count; ++i)
        if (strcmp(g_mods[i].name, name) == 0) return &g_mods[i];
    return nullptr;
}

int NvaModCount() { return g_count; }
NvaModule* NvaModAt(int i) { return i >= 0 && i < g_count ? &g_mods[i] : nullptr; }

void NvaModFault(NvaModule* m)
{
    if (m) ++m->faults;
}

const char* NvaModKindName(u8 kind)
{
    return kind == NVA_MOD_DLL ? "DLL" : "CORE";
}

void NvaModList(char* out, usize cap)
{
    if (!out || !cap) return;
    usize o = 0;
    auto add = [&](const char* s) {
        for (usize i = 0; s[i] && o + 1 < cap; ++i) out[o++] = s[i];
    };
    char line[192];
    format(line, sizeof(line), "Modules: %d (CORE static / DLL novaos-class)\n", g_count);
    add(line);
    for (int i = 0; i < g_count; ++i) {
        NvaModule& m = g_mods[i];
        format(line, sizeof(line), "  [%02d] %-5s %-16s base=%p size=%uK faults=%u %s\n",
               i, NvaModKindName(m.kind), m.name, (void*)m.base, m.size / 1024,
               (u32)m.faults, m.healthy ? "" : "FAILED");
        add(line);
    }
    out[o] = 0;
}
