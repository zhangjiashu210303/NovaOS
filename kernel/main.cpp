#include "uefi.h"
#include "types.h"
#include "serial.h"
#include "format.h"
#include "gdt.h"
#include "idt.h"
#include "paging.h"
#include "heap.h"
#include "gpu.h"
#include "gpu_drv.h"
#include "ata.h"
#include "ntfs.h"
#include "exfat.h"
#include "fs.h"
#include "volume.h"
#include "bootfs.h"
#include "audio.h"
#include "keyboard.h"
#include "mouse.h"
#include "gfx3d.h"
#include "tasking.h"
#include "shell.h"
#include "sysmem.h"
#include "power.h"
#include "cpu.h"
#include "smp.h"
#include "ttf.h"

extern "C" void cpu_halt();
extern "C" void cpu_sti();
extern "C" int _fltused;

static EFI_SYSTEM_TABLE* gST;
static EFI_BOOT_SERVICES* gBS;
static CHAR16 gText[512];
alignas(16) static Tss g_tss;

static void con_print(const char* s)
{
    if (!gST || !gST->ConOut)
        return;
    usize i = 0;
    for (; s[i] && i < 500; ++i)
        gText[i] = (CHAR16)(unsigned char)s[i];
    gText[i] = 0;
    gST->ConOut->OutputString(gST->ConOut, gText);
}

// ---------------------------------------------------------------------------
// Boot-time file preload (UEFI Simple File System)
//
// On real hardware the kernel has no USB mass-storage driver, so the NTFS
// test image from QEMU is not available and `run` used to fail with
// "NTFS is offline".  Before ExitBootServices we read GPU.CFG and the programs
// in \NOVAOS off the boot ESP into memory, and BootFs makes them available to
// the shell and PE loader afterwards.
// ---------------------------------------------------------------------------
static char g_cfgText[4096];
static bool g_cfgTextValid = false;

// Snapshot of the firmware GOP modes, taken while boot services still exist so
// the shell can show what the real hardware actually offers.
struct GopModeSnap { u32 w, h, fmt; };
static GopModeSnap g_gopModes[64];
static int g_gopCount = 0;
static int g_gopChosen = -1;

int GopModeCount() { return g_gopCount; }
bool GopModeAt(int i, u32* w, u32* h, u32* fmt)
{
    if (i < 0 || i >= g_gopCount)
        return false;
    if (w) *w = g_gopModes[i].w;
    if (h) *h = g_gopModes[i].h;
    if (fmt) *fmt = g_gopModes[i].fmt;
    return true;
}
int GopModeChosen() { return g_gopChosen; }

// Actual resolutions observed by calling SetMode (QueryMode can lie).
static GopModeSnap g_probeModes[64];
static int g_probeCount = 0;

// Diagnostic report written to \NOVAOS\MODES.TXT on the boot ESP.
static char g_modesTxt[4096];
static usize g_modesLen = 0;

static void modes_add(const char* s)
{
    if (!s) return;
    while (*s && g_modesLen + 1 < sizeof(g_modesTxt))
        g_modesTxt[g_modesLen++] = *s++;
    g_modesTxt[g_modesLen] = 0;
}

// The ESP root handle is kept open until just before ExitBootServices so the
// kernel can persist diagnostics (MODES.TXT) for the user to read on a PC.
static EFI_FILE_PROTOCOL* g_bootRoot = nullptr;
static EFI_FILE_PROTOCOL* g_diagRoot = nullptr;
static char g_bootDiag[1024];
static usize g_bootDiagLen = 0;

static void boot_diag(const char* line)
{
    if (!line) return;
    while (*line && g_bootDiagLen + 1 < sizeof(g_bootDiag))
        g_bootDiag[g_bootDiagLen++] = *line++;
    g_bootDiag[g_bootDiagLen++] = '\n';
    g_bootDiag[g_bootDiagLen] = 0;
}

static void boot_delete_root(EFI_FILE_PROTOCOL* root, const char* name)
{
    if (!root || !name) return;
    CHAR16 path[128];
    usize o = 0;
    path[o++] = '\\';
    for (usize i = 0; name[i] && o + 1 < 127; ++i)
        path[o++] = (CHAR16)name[i];
    path[o] = 0;
    EFI_FILE_PROTOCOL* f = nullptr;
    if (root->Open(root, &f, path, EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && f) {
        f->Delete(f);
        f->Close(f);
    }
}

static bool boot_write_root_text(EFI_FILE_PROTOCOL* root, const char* name,
                                 const char* text, usize len)
{
    if (!root || !name) return false;
    CHAR16 path[128];
    usize o = 0;
    path[o++] = '\\';
    for (usize i = 0; name[i] && o + 1 < 127; ++i)
        path[o++] = (CHAR16)name[i];
    path[o] = 0;
    EFI_FILE_PROTOCOL* f = nullptr;
    if (root->Open(root, &f, path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE |
                   EFI_FILE_MODE_CREATE, 0) != EFI_SUCCESS || !f)
        return false;
    UINTN sz = (UINTN)len;
    bool ok = (f->Write(f, &sz, (void*)text) == EFI_SUCCESS);
    f->Flush(f);
    f->Close(f);
    return ok;
}

static bool boot_write_text(const char* name, const char* text, usize len)
{
    if (!g_bootRoot || !name)
        return false;
    CHAR16 path[128];
    usize o = 0;
    const char* prefix = "\\NOVAOS\\";
    for (usize i = 0; prefix[i] && o + 1 < 120; ++i)
        path[o++] = (CHAR16)prefix[i];
    for (usize i = 0; name[i] && o + 1 < 127; ++i)
        path[o++] = (CHAR16)name[i];
    path[o] = 0;

    EFI_FILE_PROTOCOL* f = nullptr;
    if (g_bootRoot->Open(g_bootRoot, &f, path,
                         EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE |
                         EFI_FILE_MODE_CREATE, 0) != EFI_SUCCESS || !f)
        return false;
    UINTN sz = (UINTN)len;
    bool ok = (f->Write(f, &sz, (void*)text) == EFI_SUCCESS);
    f->Flush(f);
    f->Close(f);
    return ok;
}

static char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool name_ends_with(const char* s, const char* suffix)
{
    usize n = 0, m = 0;
    while (s[n]) ++n;
    while (suffix[m]) ++m;
    if (m > n) return false;
    for (usize i = 0; i < m; ++i)
        if (ascii_lower(s[n - m + i]) != ascii_lower(suffix[i]))
            return false;
    return true;
}

static bool preload_wanted(const char* name)
{
    return name_ends_with(name, ".EXE") || name_ends_with(name, ".CMD") ||
           name_ends_with(name, ".BAT") || name_ends_with(name, ".CFG") ||
           name_ends_with(name, ".TXT") || name_ends_with(name, ".APP") ||
           name_ends_with(name, ".DLL") || name_ends_with(name, ".PY") ||
           name_ends_with(name, ".LIB") || name_ends_with(name, ".PYC") ||
           name_ends_with(name, ".DAT") || name_ends_with(name, ".NVP") ||
           name_ends_with(name, ".NVL") ||
           name_ends_with(name, ".TTF") || name_ends_with(name, ".TTC") ||
           name_ends_with(name, ".DOCX") || name_ends_with(name, ".DOC") ||
           name_ends_with(name, ".ODT") || name_ends_with(name, ".RTF");
}

static void u16_to_ascii(const CHAR16* src, char* dst, usize cap)
{
    usize i = 0;
    if (!cap) return;
    for (; src && src[i] && i + 1 < cap; ++i)
        dst[i] = (src[i] >= 0x20 && src[i] < 0x7F) ? (char)src[i] : '?';
    dst[i] = 0;
}

static bool efi_open_path(EFI_FILE_PROTOCOL* root, const CHAR16* path,
                          EFI_FILE_PROTOCOL** out)
{
    *out = nullptr;
    if (!root)
        return false;
    return root->Open(root, out, (CHAR16*)path, EFI_FILE_MODE_READ, 0) == EFI_SUCCESS;
}

static bool efi_read_size(EFI_FILE_PROTOCOL* f, u64 size, u8** out,
                          usize* outSize, usize maxSize)
{
    if (!size || size > maxSize)
        return false;
    UINTN pages = (UINTN)((size + 4095) / 4096);
    EFI_PHYSICAL_ADDRESS addr = 0xFFFFFFFFULL;
    EFI_STATUS st = gBS->AllocatePages(AllocateMaxAddress, EfiLoaderData, pages, &addr);
    if (st != EFI_SUCCESS) {
        addr = 0;
        st = gBS->AllocatePages(AllocateAnyPages, EfiLoaderData, pages, &addr);
    }
    if (st != EFI_SUCCESS)
        return false;

    UINTN readSize = (UINTN)size;
    st = f->Read(f, &readSize, (void*)(usize)addr);
    if (st != EFI_SUCCESS && st != EFI_BUFFER_TOO_SMALL)
        return false;

    *out = (u8*)(usize)addr;
    *outSize = (usize)readSize;
    return true;
}

static bool efi_read_all(EFI_FILE_PROTOCOL* f, u8** out, usize* outSize,
                         usize maxSize)
{
    u8 infoBuf[1024];
    UINTN infoSize = sizeof(infoBuf);
    EFI_STATUS st = f->GetInfo(f, (EFI_GUID*)&EFI_FILE_INFO_ID, &infoSize, infoBuf);
    if (st == EFI_BUFFER_TOO_SMALL) {
        EFI_FILE_INFO* big = nullptr;
        if (gBS->AllocatePool(EfiLoaderData, infoSize, (void**)&big) != EFI_SUCCESS)
            return false;
        st = f->GetInfo(f, (EFI_GUID*)&EFI_FILE_INFO_ID, &infoSize, big);
        if (st != EFI_SUCCESS) {
            gBS->FreePool(big);
            serial_printf("BOOTFS: GetInfo(big) status=%llu\n", (unsigned long long)st);
            return false;
        }
        u64 size = big->FileSize;
        gBS->FreePool(big);
        return efi_read_size(f, size, out, outSize, maxSize);
    }
    if (st != EFI_SUCCESS) {
        serial_printf("BOOTFS: GetInfo status=%llu\n", (unsigned long long)st);
        return false;
    }
    EFI_FILE_INFO* info = (EFI_FILE_INFO*)infoBuf;
    return efi_read_size(f, info->FileSize, out, outSize, maxSize);
}

static void preload_one(EFI_FILE_PROTOCOL* root, const CHAR16* path,
                        const char* name)
{
    EFI_FILE_PROTOCOL* f = nullptr;
    if (!efi_open_path(root, path, &f)) {
        serial_printf("BOOTFS: open failed for %s\n", name);
        char line[160];
        format(line, sizeof(line), "open failed: %s", name);
        boot_diag(line);
        return;
    }
    u8* data = nullptr;
    usize size = 0;
    if (efi_read_all(f, &data, &size, 256 * 1024 * 1024)) {
        BootFsAdd(name, data, size);
        serial_printf("BOOTFS: %s (%u bytes)\n", name, (u32)size);
        if (name_ends_with(name, "GPU.CFG") && size < sizeof(g_cfgText)) {
            for (usize i = 0; i < size; ++i)
                g_cfgText[i] = (char)data[i];
            g_cfgText[size] = 0;
            g_cfgTextValid = true;
        }
    } else {
        serial_printf("BOOTFS: read failed for %s\n", name);
    }
    f->Close(f);
}

static void preload_dir(EFI_FILE_PROTOCOL* root, const CHAR16* dirPath)
{
    EFI_FILE_PROTOCOL* dir = nullptr;
    if (!efi_open_path(root, dirPath, &dir)) {
        serial_printf("BOOTFS: cannot open \\NOVAOS directory\n");
        boot_diag("dir \\NOVAOS open FAILED");
        return;
    }
    boot_diag("dir \\NOVAOS opened");

    u8 buf[1024];
    for (;;) {
        UINTN size = sizeof(buf);
        EFI_STATUS st = dir->Read(dir, &size, buf);
        {
            char line[160];
            format(line, sizeof(line), "dir read status=%llu size=%u info=%u",
                   (unsigned long long)st, (u32)size, (u32)sizeof(EFI_FILE_INFO));
            boot_diag(line);
        }
        if (st != EFI_SUCCESS || size < sizeof(EFI_FILE_INFO))
            break;
        EFI_FILE_INFO* fi = (EFI_FILE_INFO*)buf;
        if (fi->Attribute & EFI_FILE_DIRECTORY)
            continue;

        char name[64];
        u16_to_ascii(fi->FileName, name, sizeof(name));
        serial_printf("BOOTFS: dir entry '%s' attr=%llx size=%llu\n",
                      name, (unsigned long long)fi->Attribute,
                      (unsigned long long)fi->FileSize);
        {
            char line[160];
            format(line, sizeof(line), "entry '%s' attr=%llx size=%u wanted=%d",
                   name, (unsigned long long)fi->Attribute,
                   (u32)fi->FileSize, (int)preload_wanted(name));
            boot_diag(line);
        }
        if (!preload_wanted(name))
            continue;
        if (fi->FileSize > 256 * 1024 * 1024)
            continue;

        CHAR16 full[256];
        usize o = 0;
        while (dirPath[o] && o + 1 < 250) {
            full[o] = dirPath[o];
            ++o;
        }
        if (o && full[o - 1] != '\\' && full[o - 1] != '/')
            full[o++] = '\\';
        usize n = 0;
        while (fi->FileName[n] && o + 1 < 255)
            full[o++] = fi->FileName[n++];
        full[o] = 0;
        preload_one(root, full, name);
    }
    dir->Close(dir);
}

static void ascii_to_u16(const char* src, CHAR16* dst, usize cap)
{
    usize i = 0;
    if (!cap) return;
    for (; src[i] && i + 1 < cap; ++i)
        dst[i] = (CHAR16)(unsigned char)src[i];
    dst[i] = 0;
}

// PROGRAMS.LST, written by tools\update-usb.ps1, is more reliable than
// directory enumeration across firmware FAT drivers.
static void preload_manifest(EFI_FILE_PROTOCOL* root)
{
    EFI_FILE_PROTOCOL* f = nullptr;
    static const CHAR16* manifestPaths[] = {
        (CHAR16*)L"\\NOVAOS\\PROGRAMS.LST",
        (CHAR16*)L"NOVAOS\\PROGRAMS.LST",
        (CHAR16*)L"\\PROGRAMS.LST",
        (CHAR16*)L"PROGRAMS.LST",
    };
    for (u32 p = 0; p < 4 && !f; ++p)
        efi_open_path(root, manifestPaths[p], &f);
    if (!f) {
        boot_diag("manifest open FAILED");
        return;
    }
    boot_diag("manifest opened");
    u8* data = nullptr;
    usize size = 0;
    if (!efi_read_all(f, &data, &size, 64 * 1024)) {
        boot_diag("manifest read FAILED");
        f->Close(f);
        return;
    }
    f->Close(f);
    {
        char line[160];
        format(line, sizeof(line), "manifest bytes=%u first=%02X %02X",
               (u32)size, size > 0 ? data[0] : 0, size > 1 ? data[1] : 0);
        boot_diag(line);
    }

    char* text = (char*)data;
    usize i = 0;
    while (i < size) {
        usize start = i;
        while (i < size && text[i] != '\n' && text[i] != '\r')
            ++i;
        usize end = i;
        while (i < size && (text[i] == '\n' || text[i] == '\r'))
            ++i;
        while (start < end && (text[start] == ' ' || text[start] == '\t'))
            ++start;
        while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t'))
            --end;
        if (start == end || text[start] == '#' || text[start] == ';')
            continue;
        char name[64];
        usize n = 0;
        while (start < end && n + 1 < sizeof(name))
            name[n++] = text[start++];
        name[n] = 0;
        if (!preload_wanted(name))
            continue;

        CHAR16 full[256];
        ascii_to_u16("\\NOVAOS\\", full, 256);
        usize o = 0;
        while (full[o]) ++o;
        ascii_to_u16(name, full + o, 256 - o);
        preload_one(root, full, name);

        // Some firmwares expose a NOVAOS directory handle that reads as empty
        // even though the same files exist at the volume root.  Fall back to
        // the root path when the subdirectory load produced nothing.
        if (!BootFsFileSize(name)) {
            CHAR16 rootPath[256];
            ascii_to_u16(name, rootPath, 256);
            preload_one(root, rootPath, name);
        }
    }
    serial_printf("BOOTFS: manifest processed\n");
}

// Try one FAT volume.  Returns the number of files loaded from \NOVAOS.
// On real hardware the firmware may expose several SimpleFileSystem handles;
// the first one is often an internal ESP with no NovaOS directory.
static int preload_attempt(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs)
{
    if (!sfs) return 0;
    EFI_FILE_PROTOCOL* root = nullptr;
    EFI_STATUS ost = sfs->OpenVolume(sfs, &root);
    {
        char line[160];
        format(line, sizeof(line), "OpenVolume status=%llu root=%p",
               (unsigned long long)ost, (void*)root);
        boot_diag(line);
    }
    if (ost != EFI_SUCCESS || !root) return 0;
    if (!g_diagRoot) g_diagRoot = root;

    int before = BootFsCount();
    preload_manifest(root);
    preload_dir(root, (CHAR16*)L"\\NOVAOS");
    if (BootFsCount() == before)
        preload_dir(root, (CHAR16*)L"NOVAOS");   // some firmwares reject leading '\\'
    int loaded = BootFsCount() - before;
    {
        char line[160];
        format(line, sizeof(line), "NOVAOS files loaded=%d total=%d",
               loaded, BootFsCount());
        boot_diag(line);
        int li = BootFsIndex("PYTHON.LIB");
        if (li < 0) {
            boot_diag("PYLIB: PYTHON.LIB NOT preloaded");
        } else {
            format(line, sizeof(line), "PYLIB: PYTHON.LIB %u bytes",
                   (u32)BootFsSize(li));
            boot_diag(line);
        }
    }
    if (loaded <= 0) {
        if (g_diagRoot != root) root->Close(root);
        return 0;
    }
    g_bootRoot = root;
    return loaded;
}

static void preload_boot_files(EFI_HANDLE imageHandle)
{
    EFI_LOADED_IMAGE_PROTOCOL* li = nullptr;
    EFI_STATUS lst = ((EFI_HANDLE_PROTOCOL)gBS->HandleProtocol)(
        imageHandle, (EFI_GUID*)&EFI_LOADED_IMAGE_PROTOCOL_GUID,
        (void**)&li);
    serial_printf("BOOTFS: loaded-image status=%llu li=%p\n",
                  (unsigned long long)lst, (void*)li);

    // 1. Prefer the volume the boot image came from.
    if (li && li->DeviceHandle) {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
        ((EFI_HANDLE_PROTOCOL)gBS->HandleProtocol)(li->DeviceHandle,
                            (EFI_GUID*)&EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID,
                            (void**)&sfs);
        int n = preload_attempt(sfs);
        serial_printf("BOOTFS: image volume loaded %d file(s)\n", n);
        if (n > 0) goto found;
    }

    // 2. Fall back to the first registered filesystem.
    {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
        gBS->LocateProtocol((EFI_GUID*)&EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID,
                            nullptr, (void**)&sfs);
        int n = preload_attempt(sfs);
        serial_printf("BOOTFS: default volume loaded %d file(s)\n", n);
        if (n > 0) goto found;
    }

    // 3. Scan every SimpleFileSystem handle until \NOVAOS is found.
    {
        typedef EFI_STATUS (EFIAPI *LocateHandleBufferFn)(
            int SearchType, EFI_GUID* Protocol, void* NotificationData,
            UINTN* NumberOfHandles, EFI_HANDLE** Buffer);
        LocateHandleBufferFn locateHandles = (LocateHandleBufferFn)gBS->LocateHandleBuffer;
        if (locateHandles) {
            UINTN count = 0;
            EFI_HANDLE* handles = nullptr;
            EFI_STATUS st = locateHandles(2 /* ByProtocol */,
                (EFI_GUID*)&EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID,
                nullptr, &count, &handles);
            serial_printf("BOOTFS: enumerate SFS status=%llu count=%u\n",
                          (unsigned long long)st, (u32)count);
            if (st == EFI_SUCCESS && handles) {
                for (UINTN i = 0; i < count; ++i) {
                    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
                    st = ((EFI_HANDLE_PROTOCOL)gBS->HandleProtocol)(handles[i],
                        (EFI_GUID*)&EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID,
                        (void**)&sfs);
                    if (st != EFI_SUCCESS || !sfs) continue;
                    int n = preload_attempt(sfs);
                    serial_printf("BOOTFS: SFS[%u] loaded %d file(s)\n", (u32)i, n);
                    if (n > 0) { gBS->FreePool(handles); goto found; }
                }
                gBS->FreePool(handles);
            }
        }
    }

    serial_printf("BOOTFS: no volume containing \\NOVAOS\n");
    return;

found:
    preload_one(g_bootRoot, (CHAR16*)L"\\NOVAOS\\GPU.CFG", "GPU.CFG");
    preload_one(g_bootRoot, (CHAR16*)L"\\GPU.CFG", "GPU.CFG");
    serial_printf("BOOTFS: %d file(s) preloaded, GPU.CFG %s\n",
                  BootFsCount(), g_cfgTextValid ? "found" : "not found");
}

static u32 pick_gop_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL* gop,
                         u32 wantW, u32 wantH)
{
    u32 best = 0xFFFFFFFFu;        // largest area overall
    u32 bestLE = 0xFFFFFFFFu;      // largest area that fits within the request
    u64 bestArea = 0, bestLEArea = 0;
    u32 exact = 0xFFFFFFFFu;

    for (u32 m = 0; m < gop->Mode->MaxMode; ++m) {
        UINTN infoSize = 0;
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* info = nullptr;
        if (gop->QueryMode(gop, m, &infoSize, &info) != EFI_SUCCESS || !info)
            continue;

        u32 w = info->HorizontalResolution;
        u32 h = info->VerticalResolution;
        EFI_GRAPHICS_PIXEL_FORMAT fmt = info->PixelFormat;
        gBS->FreePool(info);
        if (fmt == PixelBltOnly || w < 640 || h < 480 || w > 7680 || h > 4320)
            continue;

        u64 area = (u64)w * (u64)h;
        if (wantW && wantH && w == wantW && h == wantH)
            exact = m;
        if (area > bestArea) {
            bestArea = area;
            best = m;
        }
        if (wantW && wantH && w <= wantW && h <= wantH && area > bestLEArea) {
            bestLEArea = area;
            bestLE = m;
        }
    }

    if (exact != 0xFFFFFFFFu)
        return exact;
    if (wantW && wantH && bestLE != 0xFFFFFFFFu)
        return bestLE;             // closest mode that still fits the panel
    return best;                   // otherwise the highest resolution offered
}

static void shell_entry_on_own_stack()
{
    cpu_sti();
    ShellRun();
    for (;;)
        cpu_halt();
}

static void start_shell_on_own_stack()
{
    // Firmware stacks are usually small (64-128 KiB) and their exact size is
    // not queryable from inside the loaded image.  Give the shell - and every
    // interpreter it hosts - a measurable stack of our own so native stack
    // probes report a realistic budget instead of tripping immediately.
    const u64 stackSize = 2ULL * 1024 * 1024;
    u8* base = (u8*)kmalloc_aligned((usize)stackSize, 16);
    if (!base) {
        serial_printf("TEB: shell stack allocation failed, staying on firmware stack\n");
        ShellRun();
        return;
    }
    u64 lo = (u64)(usize)base;
    u64 hi = (lo + stackSize - 256) & ~15ULL;   // keep slack above the first frame
    TebSetCurrentStackBounds(lo, hi);
    GdtTss()->rsp0 = hi;
    Task* self = CurrentTask();
    if (self) {
        self->stack_base = lo;
        self->stack_top = hi;
    }
    serial_printf("TEB: shell stack %p..%p (%u KiB)\n",
                  (void*)lo, (void*)hi, (u32)(stackSize / 1024));
    cpu_cli();                                 // no interrupt may land mid-switch
    stack_call(hi, shell_entry_on_own_stack);
}

static void telemetry_task(u64 arg)
{
    (void)arg;
    volatile u64 spins = 0;
    for (;;) {
        ++spins;
        thread_yield();
    }
}

static void idle_task(u64 arg)
{
    (void)arg;
    volatile u64 spins = 0;
    for (;;) {
        ++spins;
        thread_yield();
    }
}

static u64 g_totalRam = 0;
static EFI_TIME g_bootTime{};
static bool g_bootTimeValid = false;

u64 SystemMemoryBytes() { return g_totalRam; }
u32 SystemMemoryMb() { return (u32)(g_totalRam >> 20); }

// Civil-date conversion (Howard Hinnant's algorithm).  The previous code did
// `day = bootDay + secs/86400`, which produced days like "January 32" and
// never carried the hour overflow into the date.
static i64 days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    const i64 era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = (int)(y - era * 400);
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(i64 z, int* year, int* month, int* day)
{
    z += 719468;
    const i64 era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const i64 y = (i64)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    *year = (int)(y + (m <= 2));
    *month = (int)m;
    *day = (int)d;
}

void SystemClockNow(SystemTime* out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!g_bootTimeValid)
        return;

    // Convert the boot timestamp to seconds since the Unix epoch, add uptime,
    // then split it back into a civil date.  This keeps leap years and month
    // lengths correct and carries seconds/hours/days properly.
    i64 secs = days_from_civil(g_bootTime.Year, g_bootTime.Month, g_bootTime.Day) * 86400 +
               (i64)g_bootTime.Hour * 3600 + (i64)g_bootTime.Minute * 60 +
               (i64)g_bootTime.Second;
    secs += (i64)(TimerTicks() / 100);

    i64 dayIndex = secs / 86400;
    i64 rem = secs % 86400;
    if (rem < 0) {
        rem += 86400;
        --dayIndex;
    }

    int y = 0, m = 0, d = 0;
    civil_from_days(dayIndex, &y, &m, &d);
    out->year = y;
    out->month = m;
    out->day = d;
    out->hour = (int)(rem / 3600);
    out->minute = (int)((rem / 60) % 60);
    out->second = (int)(rem % 60);
}

static void memory_map_total(const void* map, UINTN mapSize, UINTN descSize)
{
    if (!map || !descSize)
        return;
    u64 total = 0;
    u8* p = (u8*)map;
    u8* end = p + mapSize;
    while (p + descSize <= end) {
        EFI_MEMORY_DESCRIPTOR* d = (EFI_MEMORY_DESCRIPTOR*)p;
        // Loader/Boot/Runtime code+data, conventional RAM, ACPI reclaim and
        // NVS all describe installed physical memory.  MMIO holes and
        // reserved ranges are intentionally excluded.
        u32 t = d->Type;
        bool ram = (t >= EfiLoaderCode && t <= EfiConventionalMemory) ||
                   t == EfiACPIReclaimMemory || t == EfiACPIMemoryNVS;
        if (ram)
            total += d->NumberOfPages * 4096ULL;
        p += descSize;
    }
    if (total)
        g_totalRam = total;
}

// Locate the firmware-provided stack region that contains the current stack
// pointer.  Interpreter runtimes (RustPython) ask GetCurrentThreadStackLimits
// how much native stack they may use, so an honest answer is required: the
// old estimate (rsp - 64 KiB) left only ~32 KiB of headroom and made deeply
// nested bootstrap code fail with RecursionError on real hardware.
static void memory_map_stack_bounds(const void* map, UINTN mapSize, UINTN descSize)
{
    if (!map || !descSize)
        return;
    u64 sp = get_rsp();
    u8* p = (u8*)map;
    u8* end = p + mapSize;
    while (p + descSize <= end) {
        EFI_MEMORY_DESCRIPTOR* d = (EFI_MEMORY_DESCRIPTOR*)p;
        u64 lo = d->PhysicalStart;
        u64 hi = lo + d->NumberOfPages * 4096ULL;
        if (sp >= lo && sp < hi) {
            TebSetDefaultStackBounds(lo, hi);
            serial_printf("TEB: stack region %p..%p (%u KiB)\n",
                          (void*)lo, (void*)hi, (u32)((hi - lo) / 1024));
            return;
        }
        p += descSize;
    }
    serial_printf("TEB: no memory descriptor contains rsp=%p\n", (void*)sp);
}

static EFI_STATUS exit_boot_services(EFI_HANDLE image)
{
    UINTN mapSize = 0, mapKey = 0, descSize = 0;
    UINT32 descVer = 0;
    gBS->GetMemoryMap(&mapSize, nullptr, &mapKey, &descSize, &descVer);
    mapSize += 8192;
    void* map = nullptr;
    if (gBS->AllocatePool(EfiLoaderData, mapSize, &map) != EFI_SUCCESS)
        return EFI_OUT_OF_RESOURCES;
    EFI_STATUS st = EFI_UNSUPPORTED;
    for (int attempt = 0; attempt < 6; ++attempt) {
        mapSize += 4096;
        st = gBS->GetMemoryMap(&mapSize, (EFI_MEMORY_DESCRIPTOR*)map, &mapKey, &descSize, &descVer);
        if (st != EFI_SUCCESS)
            continue;
        memory_map_total(map, mapSize, descSize);
        memory_map_stack_bounds(map, mapSize, descSize);
        st = gBS->ExitBootServices(image, mapKey);
        if (st == EFI_SUCCESS)
            return EFI_SUCCESS;
    }
    return st;
}

static bool guid_equal(const EFI_GUID& a, const EFI_GUID& b)
{
    if (a.Data1 != b.Data1 || a.Data2 != b.Data2 || a.Data3 != b.Data3)
        return false;
    for (int i = 0; i < 8; ++i)
        if (a.Data4[i] != b.Data4[i])
            return false;
    return true;
}

// The UEFI configuration table is the reliable way to find the ACPI RSDP on
// modern firmware; the legacy EBDA/ROM scan is only a fallback.
static void capture_acpi_rsdp(EFI_SYSTEM_TABLE* st)
{
    static const EFI_GUID acpi20 = {
        0x8868e871, 0xe4f1, 0x11d3,
        { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 }
    };
    static const EFI_GUID acpi10 = {
        0xeb9d2d30, 0x2d88, 0x11d3,
        { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d }
    };
    if (!st || !st->ConfigurationTable)
        return;
    for (UINTN i = 0; i < st->NumberOfTableEntries; ++i) {
        EFI_CONFIGURATION_TABLE& e = st->ConfigurationTable[i];
        if (guid_equal(e.VendorGuid, acpi20)) {
            PowerSetRsdp((u64)(usize)e.VendorTable);
            serial_printf("ACPI: RSDP (2.0) at %p\n", e.VendorTable);
            return;
        }
    }
    for (UINTN i = 0; i < st->NumberOfTableEntries; ++i) {
        EFI_CONFIGURATION_TABLE& e = st->ConfigurationTable[i];
        if (guid_equal(e.VendorGuid, acpi10)) {
            PowerSetRsdp((u64)(usize)e.VendorTable);
            serial_printf("ACPI: RSDP (1.0) at %p\n", e.VendorTable);
            return;
        }
    }
}

// EFI_RUNTIME_SERVICES begins with the 24-byte EFI_TABLE_HEADER, then GetTime.
// Only that first entry is needed for the desktop clock.
struct MiniRuntime {
    EFI_TABLE_HEADER Hdr;
    EFI_STATUS (EFIAPI* GetTime)(EFI_TIME*, void*);
};

extern "C" EFI_STATUS EFIAPI EfiMain(EFI_HANDLE imageHandle, EFI_SYSTEM_TABLE* systemTable)
{
    gST = systemTable;
    gBS = systemTable->BootServices;
    gBS->SetWatchdogTimer(0, 0, 0, nullptr);
    if (systemTable->RuntimeServices) {
        MiniRuntime* rt = (MiniRuntime*)systemTable->RuntimeServices;
        if (rt->GetTime && rt->GetTime(&g_bootTime, nullptr) == 0)
            g_bootTimeValid = true;
    }
    capture_acpi_rsdp(systemTable);
    cpu_cli();

    serial_init();
    serial_printf("\n=== NovaOS 64 bootstrap ===\n");
    con_print("NovaOS 64: booting...\r\n");

    // Read GPU.CFG and programs from the boot ESP while UEFI file services are
    // still available.  On real hardware this is the only file system access
    // the kernel has until a storage driver exists.
    preload_boot_files(imageHandle);

    GpuConfig earlyCfg;
    GpuConfigDefaults(&earlyCfg);
    if (g_cfgTextValid)
        GpuConfigParse(g_cfgText, &earlyCfg);

    // The firmware framebuffer is the safe fallback on real hardware.  Pick a
    // mode that matches GPU.CFG, otherwise prefer 1920x1080 > 2560x1440 >
    // 3840x2160, then the largest available mode.
    u64 fbPhys = 0;
    u32 width = 0, height = 0, pitch = 0, pixfmt = 0;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = nullptr;
    if (gBS->LocateProtocol((EFI_GUID*)&EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID, nullptr, (void**)&gop) != EFI_SUCCESS || !gop) {
        serial_printf("GOP: not available; native GPU driver will set the mode\n");
        con_print("NovaOS: no GOP, native GPU mode\r\n");
        gop = nullptr;
    } else {
        // Snapshot every mode the firmware offers (for the `modes` command).
        g_gopCount = 0;
        for (u32 m = 0; m < gop->Mode->MaxMode && g_gopCount < 64; ++m) {
            UINTN isz = 0;
            EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* mi = nullptr;
            if (gop->QueryMode(gop, m, &isz, &mi) != EFI_SUCCESS || !mi)
                continue;
            g_gopModes[g_gopCount].w = mi->HorizontalResolution;
            g_gopModes[g_gopCount].h = mi->VerticalResolution;
            g_gopModes[g_gopCount].fmt = (u32)mi->PixelFormat;
            ++g_gopCount;
            gBS->FreePool(mi);
        }

        u32 wantW = earlyCfg.width ? earlyCfg.width : 1920;
        u32 wantH = earlyCfg.height ? earlyCfg.height : 1080;
        // Keep the GOP fallback consistent with the native driver's 8-pixel
        // granularity (1366 -> 1360), otherwise a rejected mode-set leaves
        // stale width/pitch metadata and corrupts the display.
        wantW &= ~7u;
        u32 chosen = 0xFFFFFFFFu;

        if (earlyCfg.mode_index >= 0 &&
            (u32)earlyCfg.mode_index < gop->Mode->MaxMode) {
            chosen = (u32)earlyCfg.mode_index;
            serial_printf("GOP: forcing mode %u from GPU.CFG\n", chosen);
        } else {
            // Fast path: trust QueryMode, but only if it actually reaches the
            // requested resolution.
            u32 q = pick_gop_mode(gop, wantW, wantH);
            if (q != 0xFFFFFFFFu) {
                UINTN isz = 0;
                EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* qi = nullptr;
                if (gop->QueryMode(gop, q, &isz, &qi) == EFI_SUCCESS && qi) {
                    if (qi->HorizontalResolution >= wantW &&
                        qi->VerticalResolution >= wantH)
                        chosen = q;
                    gBS->FreePool(qi);
                }
            }

            // QueryMode is unreliable on some firmware (it may hide the native
            // panel mode).  Probe every mode by actually calling SetMode and
            // reading back the resulting resolution.
            if (chosen == 0xFFFFFFFFu) {
                u32 maxM = gop->Mode->MaxMode;
                if (maxM > 64) maxM = 64;
                u32 exact = 0xFFFFFFFFu, best = 0xFFFFFFFFu, bestLE = 0xFFFFFFFFu;
                u64 bestArea = 0, bestLEArea = 0;
                g_probeCount = 0;
                for (u32 m = 0; m < maxM; ++m) {
                    if (gop->SetMode(gop, m) != EFI_SUCCESS)
                        continue;
                    if (!gop->Mode || !gop->Mode->Info)
                        continue;
                    u32 w = gop->Mode->Info->HorizontalResolution;
                    u32 h = gop->Mode->Info->VerticalResolution;
                    u32 f = (u32)gop->Mode->Info->PixelFormat;
                    if (w < 640 || h < 480)
                        continue;
                    if (g_probeCount < 64) {
                        g_probeModes[g_probeCount].w = w;
                        g_probeModes[g_probeCount].h = h;
                        g_probeModes[g_probeCount].fmt = f;
                        ++g_probeCount;
                    }
                    if (f == PixelBltOnly)
                        continue;
                    u64 area = (u64)w * h;
                    if (w == wantW && h == wantH)
                        exact = m;
                    if (area > bestArea) { bestArea = area; best = m; }
                    if (w <= wantW && h <= wantH && area > bestLEArea) {
                        bestLEArea = area;
                        bestLE = m;
                    }
                }
                chosen = (exact != 0xFFFFFFFFu) ? exact
                       : (bestLE != 0xFFFFFFFFu) ? bestLE : best;
                serial_printf("GOP: probed %u modes, chose %u\n", maxM, chosen);
            }
        }
        if (chosen == 0xFFFFFFFFu)
            chosen = gop->Mode ? gop->Mode->Mode : 0;
        g_gopChosen = (int)chosen;
        EFI_STATUS ms = gop->SetMode(gop, chosen);
        if (ms != EFI_SUCCESS) {
            serial_printf("GOP: SetMode(%u) failed (%llu), keeping current\n",
                          chosen, (unsigned long long)ms);
        }
        if (gop->Mode && gop->Mode->Info) {
            fbPhys = gop->Mode->FrameBufferBase;
            width = gop->Mode->Info->HorizontalResolution;
            height = gop->Mode->Info->VerticalResolution;
            pitch = gop->Mode->Info->PixelsPerScanLine * 4;
            pixfmt = (u32)gop->Mode->Info->PixelFormat;
            if (pixfmt == (u32)PixelBitMask) {
                u32 rm = gop->Mode->Info->PixelInformation.RedMask;
                u32 gm = gop->Mode->Info->PixelInformation.GreenMask;
                u32 bm = gop->Mode->Info->PixelInformation.BlueMask;
                if (rm == 0x00FF0000 && gm == 0x0000FF00 && bm == 0x000000FF)
                    pixfmt = 1;       // 0x00RRGGBB, BGRX in memory
                else if (rm == 0x000000FF && gm == 0x0000FF00 && bm == 0x00FF0000)
                    pixfmt = 0;       // 0x00BBGGRR, RGBX in memory
                else
                    pixfmt = 1;
            }
            serial_printf("GOP: %ux%u pitch=%u format=%u fb=%p\n",
                          width, height, pitch, pixfmt, fbPhys);
            char gm[96];
            format(gm, sizeof(gm), "NovaOS: GOP %ux%u fb=%p\r\n",
                   width, height, (void*)(usize)fbPhys);
            con_print(gm);
        }
    }

    // Persist a mode report for real-hardware diagnosis, then release the boot
    // volume before ExitBootServices.
    if (g_bootRoot) {
        char tmp[192];
        g_modesLen = 0;
        g_modesTxt[0] = 0;
        modes_add("NovaOS GPU mode report\r\n");
        format(tmp, sizeof(tmp), "requested: %ux%u mode=%d\r\n",
               earlyCfg.width, earlyCfg.height, earlyCfg.mode_index);
        modes_add(tmp);
        format(tmp, sizeof(tmp), "chosen   : %d\r\n", g_gopChosen);
        modes_add(tmp);
        modes_add("firmware modes (QueryMode):\r\n");
        for (int i = 0; i < g_gopCount; ++i) {
            format(tmp, sizeof(tmp), "  %2d: %ux%u fmt=%u\r\n", i,
                   g_gopModes[i].w, g_gopModes[i].h, g_gopModes[i].fmt);
            modes_add(tmp);
        }
        modes_add("probed modes (SetMode readback):\r\n");
        for (int i = 0; i < g_probeCount; ++i) {
            format(tmp, sizeof(tmp), "  %u x %u fmt=%u\r\n",
                   g_probeModes[i].w, g_probeModes[i].h, g_probeModes[i].fmt);
            modes_add(tmp);
        }
        format(tmp, sizeof(tmp), "final    : %ux%u pitch=%u format=%u fb=%p\r\n",
               width, height, pitch, pixfmt, (void*)(usize)fbPhys);
        modes_add(tmp);
        // Diagnostics disabled: firmware FAT writes can hang on real USB.
        // g_diagRoot usually aliases g_bootRoot (both come from the same
        // OpenVolume), and closing the same protocol object twice makes the
        // firmware jump through a freed vtable - that was the #GP right after
        // the GOP mode report.
        EFI_FILE_PROTOCOL* closing = g_bootRoot;
        g_bootRoot = nullptr;
        if (g_diagRoot == closing)
            g_diagRoot = nullptr;
        closing->Close(closing);
    }
    if (g_diagRoot) {
        // Diagnostics disabled: firmware FAT writes can hang on real USB.
        g_diagRoot->Close(g_diagRoot);
        g_diagRoot = nullptr;
    }

    // Reserve physically contiguous memory for the kernel heap before the
    // firmware memory map is frozen.  Identity paging makes V == P.
    //
    // AllocateMaxAddress keeps the block below 4 GiB: every place that stores
    // the heap pointer is 64-bit, but staying low avoids both the PCI MMIO hole
    // and the 8 GiB end of the identity map.  The range is verified against
    // PagingPhysLimit() so a 192 MiB request can never land outside it.
    const u64 heapPages = 131072;    // 512 MiB (WordCraft NVP ~155 MiB)
    EFI_PHYSICAL_ADDRESS heapPhys = 0xFFFFFFFFULL;
    if (gBS->AllocatePages(AllocateMaxAddress, EfiLoaderData, heapPages, &heapPhys) != EFI_SUCCESS) {
        con_print("ERROR: no 192 MiB contiguous region below 4 GiB\r\n");
        cpu_halt();
    }
    if ((u64)heapPhys + heapPages * 4096ULL > PagingPhysLimit()) {
        con_print("ERROR: heap lies outside the identity-mapped window\r\n");
        cpu_halt();
    }
    serial_printf("Heap: %p + %u KiB\n", heapPhys, (u32)(heapPages * 4));

    con_print("NovaOS 64: leaving firmware...\r\n");
    EFI_STATUS st = exit_boot_services(imageHandle);
    if (st != EFI_SUCCESS)
        cpu_halt();

    PagingInit();
    HeapInit((void*)(usize)heapPhys, (usize)(heapPages * 4096));
    GdtInit(&g_tss);
    IdtInit();
    PicInit();
    PitInit(100);
    fpu_init();
    CpuProbe();
    SmpInit();
    SchedulerInit();

    // Bring up the disk and file system first: GPU.CFG lives on NTFS.
    AtaInit();
    NtfsInit();
    ExfatInit();

    // Enumerate every block device and probe filesystems into drive letters.
    // This builds the A:/C:/D:/Z:/N: volume table used by disks/format/wtest.
    VolEnumerate();

    GpuConfig gpuCfg;
    GpuConfigDefaults(&gpuCfg);
    bool cfgLoaded = false;
    const char* cfgSource = "defaults";
    if (GpuConfigLoadNtfs(&gpuCfg)) {
        cfgLoaded = true;
        cfgSource = "NTFS";
    } else if (GpuConfigLoadBoot(&gpuCfg)) {
        cfgLoaded = true;
        cfgSource = "boot ESP";
    } else if (g_cfgTextValid && GpuConfigParse(g_cfgText, &gpuCfg)) {
        cfgLoaded = true;
        cfgSource = "boot ESP";
    }
    if (cfgLoaded)
        serial_printf("GPU: GPU.CFG (%s) %ux%ux%u driver=%s\n", cfgSource,
                      gpuCfg.width, gpuCfg.height, gpuCfg.bpp, gpuCfg.driver);

    // Native modesetting: do not rely on the firmware's VBE/VESA/GOP mode.
    GpuDriverMode gpuMode{};
    if (GpuDriverInit(gpuCfg, &gpuMode)) {
        fbPhys = gpuMode.fb_phys;
        width = gpuMode.width;
        height = gpuMode.height;
        pitch = gpuMode.pitch;
        pixfmt = gpuMode.format;
        serial_printf("GPU: native '%s' %ux%u pitch=%u fb=%p\n",
                      GpuDriverName(), width, height, pitch, (void*)(usize)fbPhys);
    } else {
        if (!fbPhys || !width || !height) {
            serial_printf("GPU: no native driver and no firmware framebuffer\n");
            cpu_halt();
        }
        serial_printf("GPU: no native driver, keeping firmware framebuffer %ux%u\n",
                      width, height);
    }

    // On real hardware the firmware framebuffer is often placed in high MMIO
    // (frequently above 4 GiB), outside the 8 GiB identity window that
    // PagingInit() sets up.  Without an explicit mapping every drawing write
    // faults and the screen appears stuck at the firmware console.  Map the
    // whole scanout range before touching it.
    if (fbPhys && pitch && height) {
        u64 fbBytes = (u64)pitch * (u64)height + (2ULL << 20);
        if (!PagingMapIdentity(fbPhys, fbBytes))
            serial_printf("GPU: WARN could not map framebuffer %p + %llu\n",
                          (void*)(usize)fbPhys, (unsigned long long)fbBytes);
        else
            serial_printf("GPU: framebuffer %p mapped (%llu bytes)\n",
                          (void*)(usize)fbPhys, (unsigned long long)fbBytes);
    }

    // High-resolution panels: render the UI at 1920x1080 and scale it up so
    // text stays sharp at 2K/4K.  Smaller panels keep a 1:1 layout at their
    // native size instead of being shrunk (which would blur the text).
    u32 logicalW = width, logicalH = height;
    if (width >= 1920 && height >= 1080) {
        logicalW = 1920;
        logicalH = (u32)((u64)height * 1920 / width);
        if (logicalH < 1080)
            logicalH = 1080;
        if (logicalH > 1600)
            logicalH = 1600;
    }
    // A native driver that owns its scanout memory (virtio-gpu attaches this
    // exact block as the 2D resource backing store) can draw straight into it
    // -- otherwise every present copies 8 MiB from a separate backbuffer.
    void* back = nullptr;
    bool nativeActive = (gpuMode.fb_phys == fbPhys && fbPhys != 0);
    if (nativeActive && gpuMode.surface && logicalW == width && logicalH == height)
        back = gpuMode.surface;
    else
        back = kmalloc_aligned((usize)logicalW * logicalH * 4, 4096);
    if (!back || !GpuInit(fbPhys, width, height, pitch, pixfmt, back, logicalW, logicalH)) {
        serial_printf("Kernel: GPU init failed\n");
        cpu_halt();
    }
    if (!Gfx3dInit(1400, 900))
        serial_printf("Kernel: 3D buffer allocation failed\n");
    serial_printf("Kernel: ring0 ready, heap %u/%u KB\n",
                  (u32)(HeapUsed() / 1024), (u32)(HeapCapacity() / 1024));

    // Load the system TrueType face from the ESP root (float.ttf/.ttc).
    // Optional: the kernel falls back to the embedded bitmap font if absent.
    TtfInit();

    AudioInit();
    KeyboardInit();
    MouseInit(GpuWidth(), GpuHeight());
    AudioChime();

    TaskCreate("telemetry", telemetry_task, 0);
    TaskCreate("idle-worker", idle_task, 0);

    ShellInit();
    serial_printf("Kernel: GUI shell started\n");
    cpu_sti();
    start_shell_on_own_stack();
    for (;;)
        cpu_halt();
}
