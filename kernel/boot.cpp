#include "boot.h"
#include "bootfs.h"
#include "fs.h"
#include "mod.h"
#include "format.h"
#include "serial.h"
#include "heap.h"

#define NVP_HEADER_SIZE 64

static u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 rd32(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void copy_str(char* dst, usize cap, const char* src, usize n)
{
    usize i = 0;
    for (; src && i < n && i + 1 < cap; ++i) dst[i] = src[i];
    dst[i] = 0;
}

static const char* skip_ws(const char* p)
{
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    return p;
}

static const char* nova_strstr(const char* hay, const char* needle)
{
    if (!needle || !*needle) return hay;
    usize n = strlen(needle);
    for (const char* p = hay; *p; ++p)
        if (strncmp(p, needle, n) == 0) return p;
    return nullptr;
}

// Locate the value following "key" in a compact JSON object.  The manifests
// shipped in NVP packages are generated with separators=(",",":"), so this
// small scanner is sufficient and avoids pulling in a JSON library.
static const char* json_value(const char* json, const char* key)
{
    char pat[80];
    usize n = 0;
    pat[n++] = '"';
    for (usize i = 0; key[i] && n + 2 < sizeof(pat); ++i) pat[n++] = key[i];
    pat[n++] = '"';
    pat[n] = 0;

    const char* p = nova_strstr(json, pat);
    if (!p) return nullptr;
    p = skip_ws(p + n);
    if (*p == ':') p = skip_ws(p + 1);
    return p;
}

static void json_string(const char* json, const char* key, char* out,
                        usize cap, const char* fallback)
{
    const char* p = json_value(json, key);
    copy_str(out, cap, fallback, strlen(fallback));
    if (!p || *p != '"') return;
    ++p;
    usize n = 0;
    for (; *p && *p != '"' && n + 1 < cap; ++n) out[n] = *p++;
    out[n] = 0;
}

static int json_string_array(const char* json, const char* key,
                             char out[][NVA_MOD_PATH], int max)
{
    const char* p = json_value(json, key);
    if (!p || *p != '[') return 0;
    ++p;
    int n = 0;
    while (*p && n < max) {
        p = skip_ws(p);
        if (*p == ',') { ++p; continue; }
        if (*p == ']') break;
        if (*p != '"') break;
        ++p;
        usize k = 0;
        for (; *p && *p != '"' && k + 1 < NVA_MOD_PATH; ++k) out[n][k] = *p++;
        out[n][k] = 0;
        ++n;
        while (*p && *p != '"') ++p;
        if (*p == '"') ++p;
    }
    return n;
}

bool BootSystemFromNvp(const char* path)
{
    if (!path || !path[0]) path = "startsystem.nvp";

    // Read from the preloaded boot set (zero copy) or the mounted volume.
    usize size = FsFileSize(path);
    if (!size) {
        serial_printf("BOOT: '%s' not found on any volume\n", path);
        return false;
    }
    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/') base = p + 1;

    usize bootSize = 0;
    const void* boot = BootFsDataName(base, &bootSize);
    const u8* file = nullptr;
    bool onHeap = false;
    if (boot && bootSize >= size) {
        file = (const u8*)boot;
    } else {
        u8* buf = (u8*)kmalloc(size + 16, 16);
        if (!buf) return false;
        usize got = FsReadFile(path, buf, size);
        if (!got) { kfree(buf); return false; }
        file = buf;
        onHeap = true;
    }
    if (size < NVP_HEADER_SIZE || file[0] != 'N' || file[1] != 'V' ||
        file[2] != 'P' || file[3] != '1' || rd16(file + 4) != 1) {
        serial_printf("BOOT: '%s' is not a valid NVP1 package\n", path);
        if (onHeap) kfree((void*)file);
        return false;
    }

    u32 total = rd32(file + 44);
    u32 manOff = rd32(file + 20), manLen = rd32(file + 24);
    if (total > size) total = (u32)size;
    if (!manOff || !manLen || manOff > total || manLen > total - manOff) {
        serial_printf("BOOT: '%s' has a bad manifest table\n", path);
        if (onHeap) kfree((void*)file);
        return false;
    }

    char manifest[2048];
    copy_str(manifest, sizeof(manifest), (const char*)file + manOff, manLen);

    char label[64], name[64], version[32];
    json_string(manifest, "label", label, sizeof(label), "NovaOS");
    json_string(manifest, "name", name, sizeof(name), "NovaOS Startup");
    json_string(manifest, "version", version, sizeof(version), "1.0");

    serial_printf("BOOT: EFI -> %s -> %s\n", base, label);
    serial_printf("BOOT: startup set '%s %s'\n", name, version);

    char modules[8][NVA_MOD_PATH];
    int count = json_string_array(manifest, "modules", modules, 8);
    for (int i = 0; i < count; ++i) {
        if (NvaModLoadDll(modules[i]) < 0)
            serial_printf("BOOT: WARN could not load module '%s'\n", modules[i]);
    }
    serial_printf("BOOT: %d module DLL(s) ready, handoff to shell\n", count);

    if (onHeap) kfree((void*)file);
    return true;
}
