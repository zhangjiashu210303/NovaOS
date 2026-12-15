#include "dll.h"
#include "fs.h"
#include "heap.h"
#include "pe.h"
#include "serial.h"
#include "format.h"
#include "teb.h"

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static u16 d16(const u8* p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 d32(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u64 d64(const u8* p) { return (u64)d32(p) | ((u64)d32(p + 4) << 32); }

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool ieq(const char* a, const char* b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        if (lower(*a) != lower(*b)) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

static const char* find_char(const char* s, char c)
{
    for (; s && *s; ++s)
        if (*s == c) return s;
    return nullptr;
}

static bool iprefix(const char* s, const char* prefix)
{
    while (*prefix) {
        if (!*s || lower(*s) != lower(*prefix)) return false;
        ++s; ++prefix;
    }
    return true;
}

static const char* base_of(const char* path)
{
    const char* base = path;
    if (!path) return "";
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/') base = p + 1;
    return base;
}

// Compare module names ignoring the directory and an optional .DLL/.EXE
// suffix, mirroring the loose matching LoadLibrary uses in practice.
static bool module_eq(const char* a, const char* b)
{
    a = base_of(a ? a : "");
    b = base_of(b ? b : "");
    const char* ae = a + strlen(a);
    const char* be = b + strlen(b);
    if (ae - a >= 4 && ieq(ae - 4, ".dll")) ae -= 4;
    else if (ae - a >= 4 && ieq(ae - 4, ".exe")) ae -= 4;
    if (be - b >= 4 && ieq(be - 4, ".dll")) be -= 4;
    else if (be - b >= 4 && ieq(be - 4, ".exe")) be -= 4;
    usize an = (usize)(ae - a), bn = (usize)(be - b);
    if (an != bn) return false;
    for (usize i = 0; i < an; ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

static void copy_name(char* dst, usize cap, const char* src)
{
    const char* base = base_of(src);
    usize i = 0;
    for (; base[i] && i + 1 < cap; ++i) dst[i] = base[i];
    dst[i] = 0;
}

// ---------------------------------------------------------------------------
// Module registry
// ---------------------------------------------------------------------------
struct Module {
    bool used;
    bool isDll;
    bool disableThreadCalls;
    int  refs;
    char name[64];
    u8*  base;
    u32  size;
    u32  entryRva;
    u32  exportRva;
    u32  exportSize;
    u8*  deps[8];
    u8   depCount;
};

static const int MAX_MODULES = 16;
static Module g_mods[MAX_MODULES];
static Module* g_main = nullptr;

// DLLs loaded during the current program run, in load order.
static const int MAX_PROC_MODS = 32;
static u8* g_procMods[MAX_PROC_MODS];
static int g_procCount = 0;

static Module* find_by_name(const char* name)
{
    for (int i = 0; i < MAX_MODULES; ++i)
        if (g_mods[i].used && module_eq(g_mods[i].name, name))
            return &g_mods[i];
    return nullptr;
}

static Module* find_by_base(void* base)
{
    for (int i = 0; i < MAX_MODULES; ++i)
        if (g_mods[i].used && g_mods[i].base == (u8*)base)
            return &g_mods[i];
    return nullptr;
}

static Module* alloc_module()
{
    for (int i = 0; i < MAX_MODULES; ++i)
        if (!g_mods[i].used) {
            memset(&g_mods[i], 0, sizeof(g_mods[i]));
            g_mods[i].used = true;
            g_mods[i].refs = 1;
            return &g_mods[i];
        }
    return nullptr;
}

static void track_proc_module(u8* base)
{
    for (int i = 0; i < g_procCount; ++i)
        if (g_procMods[i] == base) return;
    if (g_procCount < MAX_PROC_MODS)
        g_procMods[g_procCount++] = base;
}

static void detach_module(Module* m)
{
    if (!m || !m->isDll || !m->entryRva || m->entryRva >= m->size) return;
    typedef int (*DllMainFn)(void*, u32, void*);
    DllMainFn dllmain = reinterpret_cast<DllMainFn>(m->base + m->entryRva);
    serial_printf("DLL: detach %s\n", m->name);
    dllmain(m->base, 0 /* DLL_PROCESS_DETACH */, nullptr);
}

// Drop the implicit references acquired by resolve_imports().  Called when the
// module itself is unloaded, so dependency refcounts mirror Windows.
static void release_deps(Module* m)
{
    u8* deps[sizeof(m->deps) / sizeof(m->deps[0])];
    u8 n = m->depCount;
    if (n > (u8)(sizeof(deps) / sizeof(deps[0])))
        n = (u8)(sizeof(deps) / sizeof(deps[0]));
    for (u8 i = 0; i < n; ++i) deps[i] = m->deps[i];
    m->depCount = 0;
    for (u8 i = 0; i < n; ++i) DllFree(deps[i]);
}

void DllSetMain(const char* exeName, void* base, u32 size)
{
    if (g_main) {
        g_main->base = (u8*)base;
        g_main->size = size;
        copy_name(g_main->name, sizeof(g_main->name), exeName);
        return;
    }
    Module* m = alloc_module();
    if (!m) return;
    m->isDll = false;
    m->base = (u8*)base;
    m->size = size;
    copy_name(m->name, sizeof(m->name), exeName ? exeName : "PROGRAM.EXE");
    g_main = m;
}

// ---------------------------------------------------------------------------
// Export table
// ---------------------------------------------------------------------------
static u64 export_lookup_ordinal(Module* m, u32 ordinal);

static u64 export_lookup(Module* m, const char* name)
{
    if (!m || !m->exportRva || !m->exportSize || !name || !*name) return 0;
    const u8* ed = m->base + m->exportRva;
    u32 baseOrd = d32(ed + 16);
    u32 numFuncs = d32(ed + 20);
    u32 numNames = d32(ed + 24);
    u32 funcsRva = d32(ed + 28);
    u32 namesRva = d32(ed + 32);
    u32 ordsRva = d32(ed + 36);
    if (funcsRva >= m->size || namesRva >= m->size || ordsRva >= m->size)
        return 0;

    if (name[0] == '#') {
        u32 ord = 0;
        for (const char* p = name + 1; *p >= '0' && *p <= '9'; ++p)
            ord = ord * 10 + (u32)(*p - '0');
        return export_lookup_ordinal(m, ord);
    }
    if (numNames > 4096) numNames = 4096;
    for (u32 i = 0; i < numNames; ++i) {
        u32 nrva = d32(m->base + namesRva + i * 4);
        if (nrva >= m->size) continue;
        const char* sym = (const char*)m->base + nrva;
        if (strcmp(sym, name) != 0) continue;
        u32 idx = d16(m->base + ordsRva + i * 2);
        if (idx >= numFuncs) return 0;
        u32 frva = d32(m->base + funcsRva + idx * 4);
        if (!frva) return 0;
        // Forwarded export: "OTHERDLL.Function".
        if (frva >= m->exportRva && frva < m->exportRva + m->exportSize) {
            const char* fwd = (const char*)m->base + frva;
            const char* dot = fwd;
            while (*dot && *dot != '.') ++dot;
            if (!*dot) return 0;
            char mod[64], fn[96];
            usize mi = 0;
            for (const char* p = fwd; p < dot && mi + 1 < sizeof(mod); ++p)
                mod[mi++] = *p;
            mod[mi] = 0;
            copy_name(fn, sizeof(fn), dot + 1);
            return DllResolveExport(mod, fn);
        }
        return (u64)(usize)(m->base + frva);
    }
    (void)baseOrd;
    return 0;
}

static u64 export_lookup_ordinal(Module* m, u32 ordinal)
{
    if (!m || !m->exportRva || !m->exportSize) return 0;
    const u8* ed = m->base + m->exportRva;
    u32 baseOrd = d32(ed + 16);
    u32 numFuncs = d32(ed + 20);
    u32 funcsRva = d32(ed + 28);
    if (ordinal < baseOrd) return 0;
    u32 idx = ordinal - baseOrd;
    if (idx >= numFuncs || funcsRva + idx * 4 + 4 > m->size) return 0;
    u32 frva = d32(m->base + funcsRva + idx * 4);
    if (!frva || frva >= m->size) return 0;
    return (u64)(usize)(m->base + frva);
}

// ---------------------------------------------------------------------------
// System DLL names served by the built-in shim
// ---------------------------------------------------------------------------
bool DllIsSystemName(const char* name)
{
    const char* b = base_of(name ? name : "");
    if (!*b) return false;
    static const char* const kSystem[] = {
        "kernel32.dll", "kernelbase.dll", "ntdll.dll", "user32.dll",
        "gdi32.dll", "advapi32.dll", "ole32.dll", "oleaut32.dll",
        "shell32.dll", "shlwapi.dll", "combase.dll", "comdlg32.dll",
        "ucrtbase.dll", "vcruntime140.dll", "vcruntime140_1.dll",
        "msvcp140.dll", "msvcrt.dll", "ws2_32.dll", "d2d1.dll",
        "d3d11.dll", "dxgi.dll", "winmm.dll", "imm32.dll", "version.dll",
        "userenv.dll", "bcrypt.dll", "crypt32.dll", "sechost.dll",
        "rpcrt4.dll", "dbghelp.dll", "psapi.dll", "powrprof.dll",
        "dwmapi.dll", "uxtheme.dll", "setupapi.dll", "winspool.drv",
    };
    for (usize i = 0; i < sizeof(kSystem) / sizeof(kSystem[0]); ++i)
        if (ieq(b, kSystem[i])) return true;
    // API sets (api-ms-win-crt-*.dll, api-ms-win-core-*.dll, ...).
    if (iprefix(b, "api-ms-win-") || iprefix(b, "ext-ms-"))
        return true;
    return false;
}

// ---------------------------------------------------------------------------
// Resolve imports
// ---------------------------------------------------------------------------
u64 DllResolveExport(const char* module, const char* func)
{
    if (!func) return 0;
    Module* m = find_by_name(module);
    if (m && m->isDll) {
        u64 p = export_lookup(m, func);
        if (p) return p;
    }
    return PeResolveNative(func);
}

static bool resolve_imports(Module* m)
{
    u8* img = m->base;
    usize size = m->size;
    u32 ntOff = d32(img + 0x3C);
    if (ntOff + 24 + 112 > size) return false;
    const u8* opt = img + ntOff + 24;
    u32 numDirs = d32(opt + 108);
    if (numDirs > 16) numDirs = 16;
    if (numDirs <= 1) return true;
    u32 importRva = d32(opt + 112 + 1 * 8);
    u32 importSize = d32(opt + 112 + 1 * 8 + 4);
    if (!importRva || importSize < 20 || importRva + importSize > size)
        return true;

    const u8* imp = img + importRva;
    for (u32 i = 0; i < importSize / 20; ++i) {
        const u8* d = imp + i * 20;
        u32 oft = d32(d + 0);
        u32 nameRva = d32(d + 12);
        u32 ft = d32(d + 16);
        if (!oft && !nameRva && !ft) break;
        if (!nameRva || nameRva >= size || !ft) continue;
        char dll[64];
        copy_name(dll, sizeof(dll), (const char*)img + nameRva);

        // Load the dependency now (recursively applies its relocations and
        // imports before our IAT is filled).  System DLLs map to the shim.
        void* dep = DllLoad(dll);
        if (!dep) {
            serial_printf("DLL: %s needs '%s' which is missing\n", m->name, dll);
            return false;
        }
        if (dep != (void*)0x7000) {
            bool seen = false;
            for (u8 k = 0; k < m->depCount; ++k)
                if (m->deps[k] == (u8*)dep) seen = true;
            if (!seen && m->depCount < (u8)(sizeof(m->deps) / sizeof(m->deps[0])))
                m->deps[m->depCount++] = (u8*)dep;
        }
        u32 thunkRva = oft ? oft : ft;
        for (u32 j = 0;; ++j) {
            u64 at = (u64)thunkRva + (u64)j * 8;
            u64 iat = (u64)ft + (u64)j * 8;
            if (at + 8 > size || iat + 8 > size) break;
            u64 thunk = d64(img + at);
            if (!thunk) break;
            u64 target = 0;
            if (thunk & 0x8000000000000000ULL) {
                target = export_lookup_ordinal(find_by_name(dll),
                                               (u32)(thunk & 0xFFFF));
            } else {
                u64 nrva = thunk & 0x7FFFFFFFULL;
                if (nrva + 2 >= size) break;
                target = DllResolveExport(dll, (const char*)img + nrva + 2);
            }
            if (!target) {
                serial_printf("DLL: %s unresolved import %s!%llu\n",
                              m->name, dll, (unsigned long long)thunk);
                return false;
            }
            memcpy(img + iat, &target, 8);
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Mapping
// ---------------------------------------------------------------------------
static void* map_dll(const char* path, const char* name)
{
    usize fileSize = FsFileSize(path);
    if (!fileSize) return nullptr;
    if (fileSize > 32 * 1024 * 1024) {
        serial_printf("DLL: '%s' is too large\n", path);
        return nullptr;
    }
    u8* file = (u8*)kmalloc(fileSize + 16, 16);
    if (!file) return nullptr;
    usize got = FsReadFile(path, file, fileSize + 1);
    if (got > fileSize) got = fileSize;
    if (got < 0x40 || file[0] != 'M' || file[1] != 'Z') {
        serial_printf("DLL: '%s' is not a PE image\n", path);
        return nullptr;
    }
    u32 ntOff = d32(file + 0x3C);
    if (ntOff > got || ntOff + 0x108 > got || d32(file + ntOff) != 0x00004550) {
        serial_printf("DLL: '%s' has a bad PE header\n", path);
        return nullptr;
    }
    const u8* nt = file + ntOff;
    if (d16(nt + 4) != 0x8664) {
        serial_printf("DLL: '%s' is not x86-64\n", path);
        return nullptr;
    }
    u16 sectionCount = d16(nt + 6);
    u16 optSize = d16(nt + 20);
    if (optSize < 0x70 || ntOff + 24 + optSize > got) return nullptr;
    const u8* opt = nt + 24;
    if (d16(opt) != 0x20B) {
        serial_printf("DLL: '%s' is not PE32+\n", path);
        return nullptr;
    }
    u64 imageBase = d64(opt + 24);
    u32 sizeOfImage = d32(opt + 56);
    u32 sizeOfHdrs = d32(opt + 60);
    u32 entryRva = d32(opt + 16);
    u32 numDirs = d32(opt + 108);
    if (numDirs > 16) numDirs = 16;
    // GL.DLL embeds a 320 MiB GPU texture arena (static BSS), so its
    // SizeOfImage is far larger than its 23 KiB file.  The kernel heap is
    // 1.5 GiB; allow generous image sizes so subsystem DLLs with large
    // scratch arenas can be mapped without changing their source.
    if (!sizeOfImage || sizeOfImage > 384u * 1024u * 1024u) return nullptr;

    u32 relocRva = 0, relocSize = 0, exportRva = 0, exportSize = 0;
    u32 tlsRva = 0, tlsSize = 0;
    const u8* dirs = opt + 112;
    if (numDirs > 0) { exportRva = d32(dirs); exportSize = d32(dirs + 4); }
    if (numDirs > 5) { relocRva = d32(dirs + 40); relocSize = d32(dirs + 44); }
    if (numDirs > 9) { tlsRva = d32(dirs + 72); tlsSize = d32(dirs + 76); }

    u8* img = (u8*)kmalloc_aligned(sizeOfImage, 4096);
    if (!img) {
        serial_printf("DLL: no memory for %s (%u KB)\n", name, sizeOfImage / 1024);
        return nullptr;
    }
    memset(img, 0, sizeOfImage);
    u32 hdr = sizeOfHdrs < got ? sizeOfHdrs : (u32)got;
    if (hdr > sizeOfImage) hdr = sizeOfImage;
    memcpy(img, file, hdr);

    const u8* sec = nt + 24 + optSize;
    if ((usize)(sec - file) + (usize)sectionCount * 40 > got) return nullptr;
    for (u16 i = 0; i < sectionCount; ++i) {
        const u8* s = sec + (usize)i * 40;
        u32 vsize = d32(s + 8);
        u32 vaddr = d32(s + 12);
        u32 rsize = d32(s + 16);
        u32 roff = d32(s + 20);
        if (vaddr >= sizeOfImage) continue;
        u32 copy = rsize < vsize ? rsize : vsize;
        if (copy > sizeOfImage - vaddr) copy = sizeOfImage - vaddr;
        if (roff >= got) copy = 0;
        else if (copy > got - roff) copy = (u32)(got - roff);
        if (copy) memcpy(img + vaddr, file + roff, copy);
    }

    // TLS directory (read while fields are still preferred VAs).
    u64 tlsStartRva = 0, tlsEndRva = 0, tlsIndexRva = 0, tlsCallbacksRva = 0;
    u32 tlsZero = 0;
    if (tlsRva && tlsSize >= 40 && tlsRva + 40 <= sizeOfImage) {
        const u8* td = img + tlsRva;
        u64 s = d64(td + 0), e = d64(td + 8);
        u64 idx = d64(td + 16), cb = d64(td + 24);
        tlsZero = d32(td + 32);
        if (s >= imageBase) tlsStartRva = s - imageBase;
        if (e >= imageBase) tlsEndRva = e - imageBase;
        if (idx >= imageBase) tlsIndexRva = idx - imageBase;
        if (cb >= imageBase) tlsCallbacksRva = cb - imageBase;
    }

    // Base relocations (we never map at the preferred ImageBase).
    i64 delta = (i64)((u64)(usize)img - imageBase);
    bool haveReloc = relocRva && relocSize >= 8 && relocRva + relocSize <= sizeOfImage;
    if (delta != 0 && haveReloc) {
        const u8* rel = img + relocRva;
        u32 p = 0;
        while (p + 8 <= relocSize) {
            u32 pageRva = d32(rel + p);
            u32 blockSize = d32(rel + p + 4);
            if (blockSize < 8 || blockSize > relocSize - p) break;
            u32 count = (blockSize - 8) / 2;
            for (u32 k = 0; k < count; ++k) {
                u16 e = d16(rel + p + 8 + k * 2);
                u32 type = e >> 12;
                u32 off = e & 0x0FFF;
                u64 at = (u64)pageRva + off;
                if (type == 10) {
                    if (at + 8 > sizeOfImage) continue;
                    u64 v = d64(img + at);
                    v = (u64)((i64)v + delta);
                    memcpy(img + at, &v, 8);
                } else if (type == 3) {
                    if (at + 4 > sizeOfImage) continue;
                    u32 v = d32(img + at);
                    v = (u32)((i64)v + delta);
                    memcpy(img + at, &v, 4);
                }
            }
            p += blockSize;
        }
    }

    Module* m = alloc_module();
    if (!m) {
        serial_printf("DLL: module table full\n");
        return nullptr;
    }
    m->isDll = true;
    m->base = img;
    m->size = sizeOfImage;
    m->entryRva = entryRva;
    m->exportRva = exportRva;
    m->exportSize = exportSize;
    copy_name(m->name, sizeof(m->name), name);

    if (!resolve_imports(m)) {
        release_deps(m);
        m->used = false;
        return nullptr;
    }

    if (tlsIndexRva || tlsStartRva) {
        TlsRegisterImage(img, sizeOfImage, tlsStartRva, tlsEndRva,
                         tlsIndexRva, tlsCallbacksRva, tlsZero);
    }

    if (entryRva) {
        if (entryRva >= sizeOfImage) {
            release_deps(m);
            m->used = false;
            return nullptr;
        }
        typedef int (*DllMainFn)(void*, u32, void*);
        DllMainFn dllmain = reinterpret_cast<DllMainFn>(img + entryRva);
        if (!dllmain(img, 1 /* DLL_PROCESS_ATTACH */, nullptr)) {
            serial_printf("DLL: %s DllMain refused attach\n", m->name);
            release_deps(m);
            m->used = false;
            return nullptr;
        }
    }
    serial_printf("DLL: loaded %s base=%p size=%u KB exports=%u\n",
                  m->name, (void*)img, sizeOfImage / 1024, exportSize);
    track_proc_module(img);
    return img;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void* DllLoad(const char* name)
{
    if (!name || !name[0])
        return g_main ? (void*)g_main->base : nullptr;

    Module* m = find_by_name(name);
    if (m) {
        if (m->isDll) ++m->refs;
        return (void*)m->base;
    }
    if (DllIsSystemName(name))
        return (void*)0x7000;

    char base[64];
    copy_name(base, sizeof(base), name);

    // Try the name as given, then the NOVAOS system directory, then the
    // implicit .DLL extension used by LoadLibrary.
    char candidates[4][96];
    int nc = 0;
    if (!find_char(base, '.')) {
        format(candidates[nc], sizeof(candidates[nc]), "%s.DLL", base); ++nc;
        format(candidates[nc], sizeof(candidates[nc]), "NOVAOS\\%s.DLL", base); ++nc;
    }
    format(candidates[nc], sizeof(candidates[nc]), "%s", name); ++nc;
    format(candidates[nc], sizeof(candidates[nc]), "NOVAOS\\%s", base); ++nc;
    for (int i = 0; i < nc; ++i) {
        if (!FsFileSize(candidates[i])) continue;
        void* p = map_dll(candidates[i], base);
        if (p) return p;
    }
    serial_printf("DLL: '%s' not found\n", name);
    return nullptr;
}

void* DllGetProc(void* base, const char* name)
{
    if (!base || !name || !*name) return nullptr;
    if (base == (void*)0x7000)
        return (void*)(usize)PeResolveNative(name);
    Module* m = find_by_base(base);
    if (!m) return nullptr;
    return (void*)(usize)export_lookup(m, name);
}

bool DllFree(void* base)
{
    Module* m = find_by_base(base);
    if (!m || !m->isDll) return false;
    if (m->refs > 1) {
        --m->refs;
        return true;
    }

    // Last reference.  Notify the DLL, then drop the imports it pulled in.
    // The code/data pages remain mapped for the session so stale IAT slots or
    // callbacks can never point at recycled memory; a later DllLoad maps a
    // fresh copy rather than reusing this registry entry.
    m->refs = 0;
    detach_module(m);
    m->used = false;
    release_deps(m);
    return true;
}

void DllDisableThreadCalls(void* base)
{
    Module* m = find_by_base(base);
    if (m) m->disableThreadCalls = true;
}

void DllProcessBegin()
{
    g_procCount = 0;
}

void DllProcessEnd()
{
    // Detach in reverse load order so a dependent is torn down before the
    // modules it imports.  The process is ending, so force the last reference
    // even if a program leaked a LoadLibrary call.
    for (int i = g_procCount - 1; i >= 0; --i) {
        Module* m = find_by_base(g_procMods[i]);
        if (!m || !m->isDll) continue;
        m->refs = 1;
        DllFree(m->base);
    }
    g_procCount = 0;
}

void* DllGetModule(const char* name)
{
    if (!name || !name[0])
        return g_main ? (void*)g_main->base : nullptr;
    Module* m = find_by_name(name);
    if (m) return (void*)m->base;
    if (DllIsSystemName(name)) return (void*)0x7000;
    return nullptr;
}

const char* DllModuleName(void* base)
{
    Module* m = find_by_base(base);
    return m ? m->name : nullptr;
}

void* DllFromAddress(const void* addr)
{
    const u8* p = (const u8*)addr;
    for (int i = 0; i < MAX_MODULES; ++i) {
        Module& m = g_mods[i];
        if (m.used && p >= m.base && p < m.base + m.size)
            return (void*)m.base;
    }
    return nullptr;
}
