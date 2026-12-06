#include "gpu_drv.h"
#include "ntfs.h"
#include "bootfs.h"
#include "heap.h"
#include "format.h"
#include "serial.h"
#include "idt.h"
#include "paging.h"

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static char lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool str_ieq(const char* a, const char* b){
    while (*a && *b) {
        int ca = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a;
        int cb = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

static bool str_istarts(const char* s, const char* prefix)
{
    while (*prefix) {
        int ca = (*s >= 'A' && *s <= 'Z') ? *s + 32 : *s;
        int cb = (*prefix >= 'A' && *prefix <= 'Z') ? *prefix + 32 : *prefix;
        if (!*s || ca != cb) return false;
        ++s; ++prefix;
    }
    return true;
}

static u32 parse_u32(const char* s, u32 fallback)
{
    while (*s == ' ' || *s == '\t') ++s;
    bool hex = false;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { hex = true; s += 2; }
    u32 v = 0;
    bool any = false;
    for (;; ++s) {
        u32 d;
        if (*s >= '0' && *s <= '9') d = (u32)(*s - '0');
        else if (hex && *s >= 'a' && *s <= 'f') d = (u32)(*s - 'a' + 10);
        else if (hex && *s >= 'A' && *s <= 'F') d = (u32)(*s - 'A' + 10);
        else break;
        v = v * (hex ? 16u : 10u) + d;
        any = true;
    }
    return any ? v : fallback;
}

static u64 parse_u64(const char* s, u64 fallback)
{
    while (*s == ' ' || *s == '\t') ++s;
    bool hex = false;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { hex = true; s += 2; }
    u64 v = 0;
    bool any = false;
    for (;; ++s) {
        u64 d;
        if (*s >= '0' && *s <= '9') d = (u64)(*s - '0');
        else if (hex && *s >= 'a' && *s <= 'f') d = (u64)(*s - 'a' + 10);
        else if (hex && *s >= 'A' && *s <= 'F') d = (u64)(*s - 'A' + 10);
        else break;
        v = v * (hex ? 16u : 10u) + d;
        any = true;
    }
    return any ? v : fallback;
}

static void copy_str(char* dst, usize cap, const char* src)
{
    usize i = 0;
    if (!cap) return;
    if (src) {
        for (; src[i] && i + 1 < cap; ++i)
            dst[i] = src[i];
    }
    dst[i] = 0;
}

// ---------------------------------------------------------------------------
// PCI configuration space
// ---------------------------------------------------------------------------
static u32 pci_read32(u8 bus, u8 dev, u8 fn, u8 off)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)fn << 8) | (off & 0xFC);
    outd(0xCF8, addr);
    return ind(0xCFC);
}

static void pci_write32(u8 bus, u8 dev, u8 fn, u8 off, u32 value)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)fn << 8) | (off & 0xFC);
    outd(0xCF8, addr);
    outd(0xCFC, value);
}

struct PciDev {
    u8 bus, dev, fn;
    u16 vendor, device;
    u32 bar[6];
};

static bool pci_probe(u8 bus, u8 dev, u8 fn, PciDev* out)
{
    u32 id = pci_read32(bus, dev, fn, 0);
    if (id == 0xFFFFFFFFu || (id & 0xFFFF) == 0xFFFFu)
        return false;
    out->bus = bus;
    out->dev = dev;
    out->fn = fn;
    out->vendor = (u16)(id & 0xFFFF);
    out->device = (u16)(id >> 16);
    for (int i = 0; i < 6; ++i)
        out->bar[i] = pci_read32(bus, dev, fn, (u8)(0x10 + i * 4));
    return true;
}

static bool pci_find(u16 vendor, u16 device, PciDev* out)
{
    for (u32 bus = 0; bus < 256; ++bus) {
        for (u32 dev = 0; dev < 32; ++dev) {
            for (u32 fn = 0; fn < 8; ++fn) {
                PciDev d;
                if (!pci_probe((u8)bus, (u8)dev, (u8)fn, &d))
                    continue;
                if (d.vendor == vendor && d.device == device) {
                    *out = d;
                    return true;
                }
            }
        }
    }
    return false;
}

static void pci_enable(PciDev* d)
{
    u32 cmd = pci_read32(d->bus, d->dev, d->fn, 4);
    pci_write32(d->bus, d->dev, d->fn, 4, cmd | 0x7);   // I/O + MEM + BM
}

// ---------------------------------------------------------------------------
// Bochs / QEMU stdvga (Bochs VBE DISPI)
// ---------------------------------------------------------------------------
#define DISPI_INDEX 0x1CE
#define DISPI_DATA  0x1CF

#define DISPI_ID          0
#define DISPI_XRES        1
#define DISPI_YRES        2
#define DISPI_BPP         3
#define DISPI_ENABLE      4
#define DISPI_BANK        5
#define DISPI_VIRT_WIDTH  6
#define DISPI_VIRT_HEIGHT 7
#define DISPI_X_OFFSET    8
#define DISPI_Y_OFFSET    9
#define DISPI_VIDEO_MEM   0xA

#define DISPI_DISABLED    0x00
#define DISPI_ENABLED     0x01
#define DISPI_LFB_ENABLED 0x40
#define DISPI_NOCLEARMEM  0x80

static void dispi_write(u16 index, u16 value)
{
    outw(DISPI_INDEX, index);
    outw(DISPI_DATA, value);
}

static u16 dispi_read(u16 index)
{
    outw(DISPI_INDEX, index);
    return inw(DISPI_DATA);
}

static bool dispi_present()
{
    u16 id = dispi_read(DISPI_ID);
    return id >= 0xB0C0 && id <= 0xB0CF;
}

static bool bochs_set_mode(const PciDev& d, u32 width, u32 height, u32 bpp,
                           GpuDriverMode* out)
{
    if (width < 320 || height < 200 || width > 8192 || height > 8192)
        return false;
    if (bpp != 32)
        return false;

    // Refuse modes that cannot fit in the card's video memory *before* touching
    // any register.  A partial failed mode leaves the display corrupted.
    u64 needBytes = (u64)width * height * 4;
    u16 mem64k = dispi_read(DISPI_VIDEO_MEM);
    if (mem64k && needBytes > (u64)mem64k * 65536ULL) {
        serial_printf("GPU: stdvga %ux%u needs %u KB, card has %u KB\n",
                      width, height, (u32)(needBytes / 1024),
                      (u32)mem64k * 64);
        return false;
    }

    u16 oldEnable = dispi_read(DISPI_ENABLE);
    u16 oldX = dispi_read(DISPI_XRES);
    u16 oldY = dispi_read(DISPI_YRES);
    u16 oldBpp = dispi_read(DISPI_BPP);
    u16 oldVW = dispi_read(DISPI_VIRT_WIDTH);
    u16 oldVH = dispi_read(DISPI_VIRT_HEIGHT);
    u16 oldXO = dispi_read(DISPI_X_OFFSET);
    u16 oldYO = dispi_read(DISPI_Y_OFFSET);

    dispi_write(DISPI_ENABLE, DISPI_DISABLED);
    dispi_write(DISPI_XRES, (u16)width);
    dispi_write(DISPI_YRES, (u16)height);
    dispi_write(DISPI_BPP, (u16)bpp);
    dispi_write(DISPI_VIRT_WIDTH, (u16)width);
    dispi_write(DISPI_VIRT_HEIGHT, (u16)height);
    dispi_write(DISPI_X_OFFSET, 0);
    dispi_write(DISPI_Y_OFFSET, 0);
    dispi_write(DISPI_ENABLE, DISPI_ENABLED | DISPI_LFB_ENABLED | DISPI_NOCLEARMEM);

    if (dispi_read(DISPI_XRES) != (u16)width ||
        dispi_read(DISPI_YRES) != (u16)height ||
        dispi_read(DISPI_BPP) != (u16)bpp) {
        serial_printf("GPU: stdvga rejected %ux%ux%u; restoring %ux%u\n",
                      width, height, bpp, oldX, oldY);
        dispi_write(DISPI_ENABLE, DISPI_DISABLED);
        dispi_write(DISPI_XRES, oldX);
        dispi_write(DISPI_YRES, oldY);
        dispi_write(DISPI_BPP, oldBpp);
        dispi_write(DISPI_VIRT_WIDTH, oldVW);
        dispi_write(DISPI_VIRT_HEIGHT, oldVH);
        dispi_write(DISPI_X_OFFSET, oldXO);
        dispi_write(DISPI_Y_OFFSET, oldYO);
        dispi_write(DISPI_ENABLE, oldEnable);
        return false;
    }

    // BAR0 is the 16 MiB VRAM/linear-framebuffer window on QEMU stdvga.
    u32 bar0 = pci_read32(d.bus, d.dev, d.fn, 0x10);
    if ((bar0 & 0x1) == 0) {
        u64 fb = (u64)(bar0 & ~0xFu);
        if ((bar0 & 0x6) == 0x4) {      // 64-bit BAR
            u32 hi = pci_read32(d.bus, d.dev, d.fn, 0x14);
            fb |= (u64)hi << 32;
        }
        out->fb_phys = fb;
    } else {
        return false;
    }
    if (!out->fb_phys)
        return false;

    out->width = width;
    out->height = height;
    out->pitch = width * 4;
    out->format = 1;                    // BGRX
    out->bpp = 32;
    copy_str(out->name, sizeof(out->name), "Bochs/QEMU stdvga (DISPI)");
    serial_printf("GPU: stdvga %ux%ux%u fb=%p bar0=%08X\n",
                  width, height, bpp, (void*)(usize)out->fb_phys, bar0);
    return true;
}

// ---------------------------------------------------------------------------
// Generic linear framebuffer fallback
//
// Some emulated cards (and a few simple real ones) already expose a usable
// linear framebuffer in BAR0.  We only accept it when the caller explicitly
// selects it or when no known driver matches, and never program a mode.
// ---------------------------------------------------------------------------
static bool generic_lfb(const GpuConfig& cfg, GpuDriverMode* out)
{
    // An explicit fb= address wins: this covers platform framebuffers that are
    // not described by a PCI display-controller BAR (and lets the user override
    // a wrong BAR on real hardware).
    if (cfg.fb_addr) {
        out->fb_phys = cfg.fb_addr;
        out->width = cfg.width;
        out->height = cfg.height;
        out->pitch = cfg.fb_pitch ? cfg.fb_pitch : cfg.width * 4;
        out->format = 1;
        out->bpp = 32;
        copy_str(out->name, sizeof(out->name), "explicit linear FB");
        serial_printf("GPU: explicit LFB %ux%u pitch=%u fb=%p\n",
                      out->width, out->height, out->pitch,
                      (void*)(usize)out->fb_phys);
        return true;
    }

    PciDev d;
    for (u32 bus = 0; bus < 256; ++bus) {
        for (u32 dev = 0; dev < 32; ++dev) {
            for (u32 fn = 0; fn < 8; ++fn) {
                if (!pci_probe((u8)bus, (u8)dev, (u8)fn, &d))
                    continue;
                u32 cls = pci_read32(d.bus, d.dev, d.fn, 8) >> 16;
                if ((cls & 0xFF00) != 0x0300)       // display controller
                    continue;
                u32 bar0 = d.bar[0];
                if ((bar0 & 0x1) || (bar0 & ~0xFFFFFu) == 0)
                    continue;
                u64 fb = (u64)(bar0 & ~0xFFFFFu);
                out->fb_phys = fb;
                out->width = cfg.width;
                out->height = cfg.height;
                out->pitch = cfg.fb_pitch ? cfg.fb_pitch : cfg.width * 4;
                out->format = 1;
                out->bpp = 32;
                copy_str(out->name, sizeof(out->name), "generic PCI linear FB");
                serial_printf("GPU: generic LFB %04X:%04X fb=%p\n",
                              d.vendor, d.device, (void*)(usize)fb);
                return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Virtio-GPU (modern virtio-pci, 2D scanout)
//
// The control queue is used to create a 2D resource backed by a contiguous
// block of guest memory, attach it to scanout 0, and flush damaged rectangles
// on every GpuPresent().  The surfaces are written directly by gpu.cpp.
// ---------------------------------------------------------------------------
#define VIRTIO_VENDOR        0x1AF4
#define VIRTIO_GPU_MODERN    0x1050

#define VC_DFSELECT   0
#define VC_DF         4
#define VC_GFSELECT   8
#define VC_GF        12
#define VC_STATUS    20
#define VC_Q_SELECT  22
#define VC_Q_SIZE    24
#define VC_Q_ENABLE  28
#define VC_Q_NOFF    30
#define VC_Q_DESC    32
#define VC_Q_AVAIL   40
#define VC_Q_USED    48

#define VIRTQ_DESC_F_NEXT  0x1
#define VIRTQ_DESC_F_WRITE 0x2

#define VG_CMD_GET_DISPLAY_INFO     0x0100
#define VG_CMD_RESOURCE_CREATE_2D   0x0101
#define VG_CMD_SET_SCANOUT          0x0103
#define VG_CMD_RESOURCE_FLUSH       0x0104
#define VG_CMD_TRANSFER_TO_HOST_2D  0x0105
#define VG_CMD_RESOURCE_ATTACH      0x0106
#define VG_FORMAT_B8G8R8X8          2

struct VgHdr {
    u32 type;
    u32 flags;
    u64 fence_id;
    u32 ctx_id;
    u32 padding;
};

struct VgRect {
    u32 x, y, w, h;
};

struct VgRespDisplayOne {
    VgRect r;
    u32 enabled;
    u32 flags;
};
struct VgRespDisplay {
    VgHdr hdr;
    VgRespDisplayOne pmodes[16];
};
struct VgCreate2D {
    VgHdr hdr;
    u32 resource_id;
    u32 format;
    u32 width;
    u32 height;
};
struct VgAttach {
    VgHdr hdr;
    u32 resource_id;
    u32 nr_entries;
};
struct VgMemEntry {
    u64 addr;
    u32 length;
    u32 padding;
};
struct VgSetScanout {
    VgHdr hdr;
    VgRect r;
    u32 scanout_id;
    u32 resource_id;
};
struct VgTransfer {
    VgHdr hdr;
    VgRect r;
    u64 offset;
    u32 resource_id;
    u32 padding;
};
struct VgFlush {
    VgHdr hdr;
    VgRect r;
    u32 resource_id;
    u32 padding;
};

struct VqDesc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};
struct VqUsedElem {
    u32 id;
    u32 len;
};
struct VqAvail {
    u16 flags;
    u16 idx;
    u16 ring[256];
};
struct VqUsed {
    u16 flags;
    u16 idx;
    VqUsedElem ring[256];
};

struct VirtQueue {
    u16 size;
    VqDesc* desc;
    VqAvail* avail;
    VqUsed* used;
    u16 last_used;
    volatile u16* notify;
};

struct VirtioCaps {
    u8 common_bar, notify_bar;
    u32 common_off, notify_off, notify_mul;
    bool has_common, has_notify;
};

static volatile u8* g_vc = nullptr;
static VirtQueue g_ctrlq{};
static bool g_virtio = false;
static u32 g_virtioW = 0, g_virtioH = 0;
static u32 g_virtioResId = 1;

static u8 vc_r8(u32 off) { return *(volatile u8*)(g_vc + off); }
static u16 vc_r16(u32 off) { return *(volatile u16*)(g_vc + off); }
static u32 vc_r32(u32 off) { return *(volatile u32*)(g_vc + off); }
static void vc_w8(u32 off, u8 v) { *(volatile u8*)(g_vc + off) = v; }
static void vc_w16(u32 off, u16 v) { *(volatile u16*)(g_vc + off) = v; }
static void vc_w32(u32 off, u32 v) { *(volatile u32*)(g_vc + off) = v; }
static void vc_w64(u32 off, u64 v)
{
    *(volatile u32*)(g_vc + off) = (u32)v;
    *(volatile u32*)(g_vc + off + 4) = (u32)(v >> 32);
}

static u64 pci_bar_addr(const PciDev& d, u8 idx)
{
    if (idx >= 6) return 0;
    u32 lo = pci_read32(d.bus, d.dev, d.fn, (u8)(0x10 + idx * 4));
    if (lo & 0x1)
        return (u64)(lo & ~0x3u);
    u64 a = (u64)(lo & ~0xFu);
    if ((lo & 0x6) == 0x4 && idx < 5) {
        u32 hi = pci_read32(d.bus, d.dev, d.fn, (u8)(0x10 + (idx + 1) * 4));
        a |= (u64)hi << 32;
    }
    return a;
}

static bool virtio_caps(const PciDev& d, VirtioCaps* c)
{
    memset(c, 0, sizeof(*c));
    u8 ptr = (u8)(pci_read32(d.bus, d.dev, d.fn, 0x34) & 0xFC);
    if (!ptr)
        return false;
    for (int guard = 0; ptr && guard < 64; ++guard) {
        u32 dw = pci_read32(d.bus, d.dev, d.fn, ptr);
        u8 id = (u8)(dw & 0xFF);
        u8 next = (u8)((dw >> 8) & 0xFC);
        if (id == 0x09) {
            u8 type = (u8)((dw >> 24) & 0xFF);
            u32 barField = pci_read32(d.bus, d.dev, d.fn, (u8)(ptr + 4));
            u8 bar = (u8)(barField & 0xFF);
            u32 off = pci_read32(d.bus, d.dev, d.fn, (u8)(ptr + 8));
            if (type == 1) {
                c->has_common = true;
                c->common_bar = bar;
                c->common_off = off;
            } else if (type == 2) {
                c->has_notify = true;
                c->notify_bar = bar;
                c->notify_off = off;
                c->notify_mul = pci_read32(d.bus, d.dev, d.fn, (u8)(ptr + 16));
            }
        }
        ptr = next;
    }
    return c->has_common && c->has_notify;
}

static bool vq_setup(VirtQueue* q, u16 index)
{
    vc_w16(VC_Q_SELECT, index);
    u16 max = vc_r16(VC_Q_SIZE);
    if (!max)
        return false;
    u16 size = max > 64 ? 64 : max;
    q->size = size;
    q->desc = (VqDesc*)kmalloc_aligned(sizeof(VqDesc) * size, 16);
    q->avail = (VqAvail*)kmalloc_aligned(4 + 2 * size + 2, 2);
    q->used = (VqUsed*)kmalloc_aligned(4 + 8 * size + 2, 4);
    if (!q->desc || !q->avail || !q->used)
        return false;
    memset(q->desc, 0, sizeof(VqDesc) * size);
    memset(q->avail, 0, 4 + 2 * size + 2);
    memset(q->used, 0, 4 + 8 * size + 2);
    q->last_used = 0;

    vc_w64(VC_Q_DESC, (u64)(usize)q->desc);
    vc_w64(VC_Q_AVAIL, (u64)(usize)q->avail);
    vc_w64(VC_Q_USED, (u64)(usize)q->used);

    u16 noff = vc_r16(VC_Q_NOFF);
    (void)noff;
    q->notify = nullptr;                // caller recomputes with the multiplier
    vc_w16(VC_Q_ENABLE, 1);
    return true;
}

static bool vq_send(VirtQueue* q, const void* cmd, u32 cmdLen,
                    void* resp, u32 respLen)
{
    if (!q || !q->desc || !q->avail || !q->used)
        return false;
    q->desc[0].addr = (u64)(usize)cmd;
    q->desc[0].len = cmdLen;
    q->desc[0].flags = VIRTQ_DESC_F_NEXT;
    q->desc[0].next = 1;
    q->desc[1].addr = (u64)(usize)resp;
    q->desc[1].len = respLen;
    q->desc[1].flags = VIRTQ_DESC_F_WRITE;
    q->desc[1].next = 0;

    u16 slot = (u16)(q->avail->idx % q->size);
    q->avail->ring[slot] = 0;
    outb(0x80, 0);
    ++q->avail->idx;
    outb(0x80, 0);
    if (q->notify)
        *q->notify = 0;
    outb(0x80, 0);

    u64 start = TimerTicks();
    while (q->used->idx == q->last_used) {
        if (TimerTicks() - start > 300) {  // 3 seconds
            serial_printf("GPU: vq timeout avail=%u used=%u last=%u\n",
                          q->avail->idx, q->used->idx, q->last_used);
            return false;
        }
        outb(0x80, 0);
    }
    ++q->last_used;
    outb(0x80, 0);
    return true;
}

static bool vg_cmd(u32 type, const void* req, u32 reqLen, void* resp, u32 respLen)
{
    VgHdr* h = (VgHdr*)resp;
    memset(resp, 0, respLen);
    if (!vq_send(&g_ctrlq, req, reqLen, resp, respLen))
        return false;
    if ((h->type & 0xFF00) != 0x1100) {
        serial_printf("GPU: vg cmd %04X -> resp %04X\n", type, h->type);
        return false;
    }
    return true;
}

static bool virtio_gpu_init(const PciDev& d, const GpuConfig& cfg,
                            GpuDriverMode* out)
{
    VirtioCaps caps;
    if (!virtio_caps(d, &caps)) {
        serial_printf("GPU: virtio caps missing\n");
        return false;
    }

    u64 commonBase = pci_bar_addr(d, caps.common_bar);
    u64 notifyBase = pci_bar_addr(d, caps.notify_bar);
    if (!commonBase || !notifyBase)
        return false;
    if (!PagingMapIdentity(commonBase, 0x10000) ||
        !PagingMapIdentity(notifyBase, 0x10000)) {
        serial_printf("GPU: virtio BAR mapping failed\n");
        return false;
    }
    g_vc = (volatile u8*)(usize)(commonBase + caps.common_off);

    vc_w8(VC_STATUS, 0);
    for (int i = 0; i < 10000 && vc_r8(VC_STATUS) != 0; ++i)
        outb(0x80, 0);

    vc_w8(VC_STATUS, 1);                // ACKNOWLEDGE
    vc_w8(VC_STATUS, 1 | 2);            // + DRIVER

    vc_w32(VC_DFSELECT, 0);
    (void)vc_r32(VC_DF);
    vc_w32(VC_DFSELECT, 1);
    u32 devHi = vc_r32(VC_DF);

    vc_w32(VC_GFSELECT, 0);
    vc_w32(VC_GF, 0);
    vc_w32(VC_GFSELECT, 1);
    vc_w32(VC_GF, devHi & 1);           // VIRTIO_F_VERSION_1

    vc_w8(VC_STATUS, 1 | 2 | 8);        // FEATURES_OK
    if (!(vc_r8(VC_STATUS) & 8)) {
        serial_printf("GPU: virtio FEATURES_OK rejected (status %u)\n",
                      vc_r8(VC_STATUS));
        return false;
    }

    if (!vq_setup(&g_ctrlq, 0)) {
        serial_printf("GPU: virtio control queue setup failed\n");
        return false;
    }
    vc_w16(VC_Q_SELECT, 0);
    u16 noff = vc_r16(VC_Q_NOFF);
    g_ctrlq.notify = (volatile u16*)(usize)(notifyBase + caps.notify_off +
                                            (u64)noff * caps.notify_mul);

    vc_w8(VC_STATUS, 1 | 2 | 8 | 4);    // DRIVER_OK

    u32 w = cfg.width, h = cfg.height;
    if (w < 320 || h < 200 || w > 4096 || h > 4096) {
        w = 1920;
        h = 1080;
    }

    u8 resp[512];
    VgHdr info{};
    info.type = VG_CMD_GET_DISPLAY_INFO;
    if (vg_cmd(VG_CMD_GET_DISPLAY_INFO, &info, sizeof(info),
               resp, sizeof(VgRespDisplay))) {
        VgRespDisplay* di = (VgRespDisplay*)resp;
        for (int i = 0; i < 16; ++i) {
            if (di->pmodes[i].enabled) {
                serial_printf("GPU: virtio scanout %d %ux%u\n", i,
                              di->pmodes[i].r.w, di->pmodes[i].r.h);
                break;
            }
        }
    } else {
        serial_printf("GPU: virtio display-info failed\n");
    }
    serial_printf("GPU: virtio creating %ux%u resource\n", w, h);

    u8* surface = (u8*)kmalloc_aligned((usize)w * h * 4, 4096);
    if (!surface) {
        serial_printf("GPU: virtio surface allocation failed\n");
        return false;
    }
    memset(surface, 0, (usize)w * h * 4);

    VgCreate2D create{};
    create.hdr.type = VG_CMD_RESOURCE_CREATE_2D;
    create.resource_id = g_virtioResId;
    create.format = VG_FORMAT_B8G8R8X8;
    create.width = w;
    create.height = h;
    if (!vg_cmd(VG_CMD_RESOURCE_CREATE_2D, &create, sizeof(create),
                resp, sizeof(VgHdr))) {
        serial_printf("GPU: virtio resource create failed\n");
        return false;
    }

    struct {
        VgAttach a;
        VgMemEntry e;
    } attach{};
    attach.a.hdr.type = VG_CMD_RESOURCE_ATTACH;
    attach.a.resource_id = g_virtioResId;
    attach.a.nr_entries = 1;
    attach.e.addr = (u64)(usize)surface;
    attach.e.length = w * h * 4;
    if (!vg_cmd(VG_CMD_RESOURCE_ATTACH, &attach, sizeof(attach),
                resp, sizeof(VgHdr))) {
        serial_printf("GPU: virtio attach backing failed\n");
        return false;
    }

    VgSetScanout scan{};
    scan.hdr.type = VG_CMD_SET_SCANOUT;
    scan.r.w = w;
    scan.r.h = h;
    scan.scanout_id = 0;
    scan.resource_id = g_virtioResId;
    if (!vg_cmd(VG_CMD_SET_SCANOUT, &scan, sizeof(scan), resp, sizeof(VgHdr))) {
        serial_printf("GPU: virtio set scanout failed\n");
        return false;
    }

    g_virtio = true;
    g_virtioW = w;
    g_virtioH = h;

    out->fb_phys = (u64)(usize)surface;
    out->surface = surface;
    out->width = w;
    out->height = h;
    out->pitch = w * 4;
    out->format = 1;
    out->bpp = 32;
    copy_str(out->name, sizeof(out->name), "Virtio-GPU (2D)");
    serial_printf("GPU: virtio-gpu %ux%ux32 fb=%p\n", w, h, (void*)surface);
    return true;
}

static void virtio_present()
{
    if (!g_virtio)
        return;
    u8 resp[64];
    VgTransfer t{};
    t.hdr.type = VG_CMD_TRANSFER_TO_HOST_2D;
    t.r.w = g_virtioW;
    t.r.h = g_virtioH;
    t.offset = 0;
    t.resource_id = g_virtioResId;
    vg_cmd(VG_CMD_TRANSFER_TO_HOST_2D, &t, sizeof(t), resp, sizeof(VgHdr));

    VgFlush f{};
    f.hdr.type = VG_CMD_RESOURCE_FLUSH;
    f.r.w = g_virtioW;
    f.r.h = g_virtioH;
    f.resource_id = g_virtioResId;
    vg_cmd(VG_CMD_RESOURCE_FLUSH, &f, sizeof(f), resp, sizeof(VgHdr));
}

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------
static char g_activeName[48] = "none";
static PciDev g_activeDev{};
static bool g_hasActive = false;
static GpuConfig g_activeCfg{};

void GpuConfigDefaults(GpuConfig* cfg)
{
    if (!cfg) return;
    cfg->width = 1920;
    cfg->height = 1080;
    cfg->bpp = 32;
    cfg->fb_addr = 0;
    cfg->fb_pitch = 0;
    cfg->mode_index = -1;
    copy_str(cfg->driver, sizeof(cfg->driver), "auto");
}

bool GpuConfigParse(const char* text, GpuConfig* cfg)
{
    if (!text || !cfg)
        return false;

    bool any = false;
    const char* p = text;
    while (*p) {
        const char* line = p;
        while (*p && *p != '\n' && *p != '\r')
            ++p;
        usize len = (usize)(p - line);
        while (*p == '\r' || *p == '\n')
            ++p;

        while (len && (*line == ' ' || *line == '\t')) {
            ++line;
            --len;
        }
        if (!len || *line == '#' || *line == ';')
            continue;

        const char* eq = line;
        usize keyLen = 0;
        while (keyLen < len && eq[keyLen] != '=')
            ++keyLen;
        if (keyLen >= len)
            continue;

        // Trim trailing spaces from the key.
        usize k = keyLen;
        while (k && (line[k - 1] == ' ' || line[k - 1] == '\t'))
            --k;

        auto key_is = [&](const char* name) -> bool {
            usize n = 0;
            while (name[n]) {
                if (n >= k || lower_ascii(line[n]) != lower_ascii(name[n]))
                    return false;
                ++n;
            }
            return n == k;
        };

        const char* v = line + keyLen + 1;
        if (key_is("width")) {
            cfg->width = parse_u32(v, cfg->width);
            any = true;
        } else if (key_is("height")) {
            cfg->height = parse_u32(v, cfg->height);
            any = true;
        } else if (key_is("bpp") || key_is("depth")) {
            cfg->bpp = parse_u32(v, cfg->bpp);
            any = true;
        } else if (key_is("fb")) {
            cfg->fb_addr = parse_u64(v, cfg->fb_addr);
            any = true;
        } else if (key_is("pitch")) {
            cfg->fb_pitch = parse_u32(v, cfg->fb_pitch);
            any = true;
        } else if (key_is("mode") || key_is("gop") || key_is("gopmode")) {
            cfg->mode_index = (int)parse_u32(v, (u32)cfg->mode_index);
            any = true;
        } else if (key_is("driver")) {
            while (*v == ' ' || *v == '\t')
                ++v;
            usize n = 0;
            while (v[n] && v[n] != ' ' && v[n] != '\t' && v[n] != '\r' &&
                   v[n] != '\n' && n + 1 < sizeof(cfg->driver)) {
                cfg->driver[n] = v[n];
                ++n;
            }
            cfg->driver[n] = 0;
            any = true;
        }
    }
    // Bochs/QEMU stdvga (and many real LFB controllers) require a width that
    // is a multiple of 8.  Panels such as 1366x768 would otherwise be
    // rejected, leaving the firmware metadata stale and the framebuffer
    // corrupted.  Round down here so the whole boot path agrees on one mode.
    if (cfg->width >= 640)
        cfg->width &= ~7u;
    return any;
}

bool GpuConfigLoadNtfs(GpuConfig* cfg)
{
    if (!cfg || !NtfsReady())
        return false;
    usize size = NtfsFileSize("GPU.CFG");
    if (!size || size > 4096)
        return false;
    char* buf = (char*)kmalloc(size + 1, 16);
    if (!buf)
        return false;
    usize got = NtfsReadFile("GPU.CFG", buf, size + 1);
    if (!got)
        return false;
    buf[got < size ? got : size] = 0;
    bool any = GpuConfigParse(buf, cfg);
    return any;
}

bool GpuConfigLoadBoot(GpuConfig* cfg)
{
    if (!cfg || !BootFsReady())
        return false;
    usize size = BootFsFileSize("GPU.CFG");
    if (!size || size > 4096)
        return false;
    char* buf = (char*)kmalloc(size + 1, 16);
    if (!buf)
        return false;
    usize got = BootFsReadFile("GPU.CFG", buf, size + 1);
    if (!got)
        return false;
    buf[got < size ? got : size] = 0;
    bool any = GpuConfigParse(buf, cfg);
    return any;
}

bool GpuDriverInit(const GpuConfig& cfg, GpuDriverMode* out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    g_activeCfg = cfg;
    g_hasActive = false;

    // Explicitly keep the firmware's GOP/VBE framebuffer.  This is the safe
    // choice on real hardware when a native mode-set is wrong or unavailable.
    if (str_ieq(cfg.driver, "gop") || str_ieq(cfg.driver, "firmware") ||
        str_ieq(cfg.driver, "none")) {
        serial_printf("GPU: driver=%s, keeping firmware framebuffer\n",
                      cfg.driver);
        return false;
    }

    bool wantBochs = str_ieq(cfg.driver, "auto") ||
                     str_ieq(cfg.driver, "stdvga") ||
                     str_ieq(cfg.driver, "bochs") ||
                     str_ieq(cfg.driver, "qemu");

    if (wantBochs) {
        PciDev d;
        if (pci_find(0x1234, 0x1111, &d)) {
            pci_enable(&d);
            if (dispi_present() &&
                bochs_set_mode(d, cfg.width, cfg.height, cfg.bpp, out)) {
                copy_str(g_activeName, sizeof(g_activeName), out->name);
                g_activeDev = d;
                g_hasActive = true;
                return true;
            }
            serial_printf("GPU: Bochs stdvga found but DISPI mode set failed\n");
        }
    }

    bool wantVirtio = str_ieq(cfg.driver, "auto") ||
                      str_ieq(cfg.driver, "virtio") ||
                      str_ieq(cfg.driver, "virtio-gpu");
    if (wantVirtio) {
        PciDev d;
        if (pci_find(VIRTIO_VENDOR, VIRTIO_GPU_MODERN, &d)) {
            pci_enable(&d);
            if (virtio_gpu_init(d, cfg, out)) {
                copy_str(g_activeName, sizeof(g_activeName), out->name);
                g_activeDev = d;
                g_hasActive = true;
                return true;
            }
            serial_printf("GPU: virtio-gpu found but init failed\n");
        }
    }

    // A generic PCI BAR is only a framebuffer by convention, not a guarantee:
    // it may be an MMIO window, a tiled surface, or have a pitch we did not
    // program.  Using it under "auto" on real hardware corrupts the display
    // ("花屏").  Only use it when explicitly requested or when fb= is given;
    // otherwise let main.cpp keep the firmware GOP framebuffer, which has
    // known-good geometry and format.
    if (str_ieq(cfg.driver, "lfb") || cfg.fb_addr != 0) {
        if (generic_lfb(cfg, out)) {
            copy_str(g_activeName, sizeof(g_activeName), out->name);
            g_hasActive = true;
            return true;
        }
    }

    serial_printf("GPU: no native driver for '%s'\n", cfg.driver);
    return false;
}

const char* GpuDriverName()
{
    return g_activeName;
}

bool GpuDriverSetMode(u32 width, u32 height, u32 bpp)
{
    if (!g_hasActive)
        return false;
    if (!str_istarts(g_activeName, "Bochs"))
        return false;
    GpuDriverMode m{};
    if (!bochs_set_mode(g_activeDev, width, height, bpp, &m))
        return false;
    g_activeCfg.width = width;
    g_activeCfg.height = height;
    g_activeCfg.bpp = bpp;
    return true;
}

bool GpuDriverPresentFrame()
{
    if (!g_virtio)
        return false;
    virtio_present();
    return true;
}
