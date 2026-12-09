#include "virtio.h"
#include "paging.h"
#include "format.h"
#include "serial.h"
#include "heap.h"
#include "idt.h"

// ---------------------------------------------------------------------------
// PCI config space access (own copy: net.cpp keeps its helper private).
// ---------------------------------------------------------------------------
static u32 pci_read(u8 bus, u8 slot, u8 func, u8 off)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (off & 0xFC);
    outd(0xCF8, addr);
    return ind(0xCFC);
}

static void pci_write(u8 bus, u8 slot, u8 func, u8 off, u32 val)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (off & 0xFC);
    outd(0xCF8, addr);
    outd(0xCFC, val);
}

static u64 pci_bar(u8 bus, u8 slot, u8 func, int index)
{
    u8 off = (u8)(0x10 + index * 4);
    u32 lo = pci_read(bus, slot, func, off);
    if (lo & 1) return 0;                       // I/O space, not MMIO
    u64 base = lo & ~0xFULL;
    if (((lo >> 1) & 3) == 2 && index < 5) {    // 64-bit BAR
        u32 hi = pci_read(bus, slot, func, (u8)(off + 4));
        base |= (u64)hi << 32;
    }
    return base;
}

// Identity-map (or MMIO-map) a physical BAR and return a usable pointer.
static volatile u8* map_bar(u64 phys, u64 len)
{
    if (!phys) return nullptr;
    u64 rounded = (len + 0xFFF) & ~0xFFFULL;
    if (!rounded) rounded = 0x1000;
    u64 v = phys < PagingPhysLimit()
          ? (PagingMapIdentity(phys, rounded) ? phys : 0)
          : PagingMapMmio(phys, rounded);
    return v ? (volatile u8*)v : nullptr;
}

static const char* virtio_kind(u16 device)
{
    switch (device) {
    case 0x1000: case 0x1041: return "net";
    case 0x1001: case 0x1042: return "blk";
    case 0x1002: case 0x1045: return "balloon";
    case 0x1003: case 0x1043: return "console";
    case 0x1004: case 0x1044: return "scsi";
    case 0x1005: case 0x1046: return "rng";
    case 0x1009: case 0x1049: return "vsock";
    case 0x1050: return "gpu";
    case 0x1051: return "input";
    case 0x1052: return "crypto";
    case 0x1053: return "sound";
    case 0x1059: return "9p";
    default:     return "virtio";
    }
}

// ---------------------------------------------------------------------------
// One device record.
// ---------------------------------------------------------------------------
struct VirtioDev {
    u16 vendor, device;
    u8  bus, slot, func;
    u16 numQueues;
    u32 devFeaturesLo;
    u8  status;
    u64 commonPhys, notifyPhys, devPhys;
    u64 commonVa,   notifyVa,   devVa;
    u32 notifyMul;
    char line[96];
};

static const int MAX_VIRTIO = 8;
static VirtioDev g_vd[MAX_VIRTIO];
static int g_vcount = 0;

static bool parse_caps(u8 bus, u8 slot, u8 func, VirtioDev* d)
{
    u16 status = (u16)(pci_read(bus, slot, func, 4) >> 16);
    if (!(status & 0x10)) return false;          // no capability list
    u8 cap = (u8)(pci_read(bus, slot, func, 0x34) & 0xFC);
    int guard = 0;
    while (cap && guard++ < 48) {
        u32 hdr = pci_read(bus, slot, func, cap);
        u8 id = (u8)(hdr & 0xFF);
        u8 next = (u8)((hdr >> 8) & 0xFC);
        if (id == 0x09) {                        // vendor specific = virtio
            u8  cfgType = (u8)((hdr >> 24) & 0xFF);
            u8  barIdx  = (u8)(pci_read(bus, slot, func, (u8)(cap + 4)) & 0xFF);
            u32 offset  = pci_read(bus, slot, func, (u8)(cap + 8));
            u32 length  = pci_read(bus, slot, func, (u8)(cap + 12));
            u64 bar = pci_bar(bus, slot, func, barIdx);
            u64 phys = bar + offset;
            if (cfgType == 1) { d->commonPhys = phys; d->commonVa = (u64)map_bar(phys, length); }
            else if (cfgType == 2) {
                d->notifyPhys = phys;
                d->notifyVa = (u64)map_bar(phys, length);
                d->notifyMul = pci_read(bus, slot, func, (u8)(cap + 16));
            }
            else if (cfgType == 4) { d->devPhys = phys; d->devVa = (u64)map_bar(phys, length); }
        }
        cap = next;
    }
    return d->commonVa != 0;
}

// Fill one record from a PCI address; returns false when it is not virtio or
// the capability chain cannot be reached.
static bool probe_one(u8 bus, u8 slot, u8 func, VirtioDev* d)
{
    u32 id = pci_read(bus, slot, func, 0);
    u16 vendor = (u16)(id & 0xFFFF), device = (u16)(id >> 16);
    if (vendor != 0x1AF4) return false;          // Red Hat / VirtIO
    if (device < 0x1000 || device > 0x107F) return false;

    memset(d, 0, sizeof(*d));
    d->vendor = vendor; d->device = device;
    d->bus = bus; d->slot = slot; d->func = func;

    parse_caps(bus, slot, func, d);

    // Read-only peek at the common config: how many queues and which feature
    // bits the device offers.
    if (d->commonVa) {
        volatile u8* c = (volatile u8*)d->commonVa;
        d->numQueues = (u16)(c[0x12] | (c[0x13] << 8));
        d->devFeaturesLo = (u32)c[0] | ((u32)c[1] << 8) |
                           ((u32)c[2] << 16) | ((u32)c[3] << 24);
        d->status = c[0x14];
    }

    // Enable MMIO decoding + bus mastering so the device is usable.
    u32 cmd = pci_read(bus, slot, func, 4);
    pci_write(bus, slot, func, 4, cmd | 0x7);

    format(d->line, sizeof(d->line),
           "%s [%04x:%04x] %uq cfg@%08x%08x notify@%08x%08x st=%u",
           virtio_kind(device), vendor, device, (u32)d->numQueues,
           (u32)(d->commonPhys >> 32), (u32)d->commonPhys,
           (u32)(d->notifyPhys >> 32), (u32)d->notifyPhys, (u32)d->status);
    return true;
}

bool VirtioInit()
{
    g_vcount = 0;
    for (u32 bus = 0; bus < 256 && g_vcount < MAX_VIRTIO; ++bus)
        for (u32 slot = 0; slot < 32 && g_vcount < MAX_VIRTIO; ++slot)
            for (u32 func = 0; func < 8 && g_vcount < MAX_VIRTIO; ++func) {
                VirtioDev& d = g_vd[g_vcount];
                if (!probe_one((u8)bus, (u8)slot, (u8)func, &d))
                    continue;
                serial_printf("VirtIO: %s\n", d.line);
                ++g_vcount;
            }
    if (!g_vcount)
        serial_printf("VirtIO: no virtio devices found\n");
    return g_vcount > 0;
}

int VirtioCount() { return g_vcount; }

const char* VirtioLine(int i)
{
    return (i >= 0 && i < g_vcount) ? g_vd[i].line : "";
}

// ===========================================================================
// virtio-gpu: control virtqueue + 2D scanout
// ===========================================================================
#define VIRTIO_GPU_MODERN 0x1050

// Common configuration structure offsets (VirtIO 1.x, little endian).
#define VC_DFSELECT  0x00
#define VC_DF        0x04
#define VC_GFSELECT  0x08
#define VC_GF        0x0C
#define VC_STATUS    0x14
#define VC_QSELECT   0x16
#define VC_QSIZE     0x18
#define VC_QENABLE   0x1C
#define VC_QNOFF     0x1E
#define VC_QDESC     0x20
#define VC_QAVAIL    0x28
#define VC_QUSED     0x30

#define VIRTIO_STATUS_ACKNOWLEDGE 0x01
#define VIRTIO_STATUS_DRIVER      0x02
#define VIRTIO_STATUS_DRIVER_OK   0x04
#define VIRTIO_STATUS_FEATURES_OK 0x08
#define VIRTIO_STATUS_FAILED      0x80

#define VQ_F_NEXT  0x1
#define VQ_F_WRITE 0x2

// 2D command values from Linux include/uapi/linux/virtio_gpu.h and rcore-os/
// virtio-drivers src/device/gpu/mod.rs (Command constants) -- kept identical.
#define VG_CMD_GET_DISPLAY_INFO    0x0100
#define VG_CMD_RESOURCE_CREATE_2D  0x0101
#define VG_CMD_RESOURCE_UNREF      0x0102
#define VG_CMD_SET_SCANOUT         0x0103
#define VG_CMD_RESOURCE_FLUSH      0x0104
#define VG_CMD_TRANSFER_TO_HOST_2D 0x0105
#define VG_CMD_RESOURCE_ATTACH     0x0106
#define VG_CMD_RESOURCE_DETACH     0x0107
#define VG_CMD_GET_EDID            0x010A   // VIRTIO_GPU_F_EDID (feature bit 1)

// Cursor commands travel on virtqueue 1 (QUEUE_CURSOR in rcore).
#define VG_CMD_UPDATE_CURSOR       0x0300
#define VG_CMD_MOVE_CURSOR         0x0301

#define VG_RESP_OK_NODATA  0x1100
#define VG_RESP_OK_DISPLAY 0x1101
#define VG_RESP_OK_EDID    0x1104

// Device-specific feature bits (device_feature low dword).  Linux uapi
// VIRTIO_GPU_F_*: VIRGL=0, EDID=1, RESOURCE_UUID=2, RESOURCE_BLOB=3,
// CONTEXT_INIT=4.  We only consume EDID; 2D scanout needs no device features.
#define VG_F_VIRGL          (1u << 0)
#define VG_F_EDID           (1u << 1)
#define VG_F_RESOURCE_UUID  (1u << 2)
#define VG_F_RESOURCE_BLOB  (1u << 3)
#define VG_F_CONTEXT_INIT   (1u << 4)

#define VG_QUEUE_CURSOR      1      // control = 0, cursor = 1 (rcore/Linux)
#define VG_CURSOR_SIZE       64     // QEMU virtio-gpu ARGB cursor is 64x64
#define VG_RESOURCE_CURSOR   0xDADA // rcore RESOURCE_ID_CURSOR

// Native pixels are EFI BlueGreenRedReserved8 (bytes B,G,R,X) == B8G8R8X8.
#define VG_FORMAT_B8G8R8X8 2

struct VgHdr {
    u32 type;
    u32 flags;
    u64 fenceId;
    u32 ctxId;
    u8  ringIdx;
    u8  pad[3];
};
struct VgRect { u32 x, y, w, h; };
struct VgDisplayOne { VgRect r; u32 enabled; u32 flags; };
struct VgRespDisplay { VgHdr hdr; VgDisplayOne pmodes[16]; };
struct VgCreate2D {
    VgHdr hdr;
    u32 resourceId;
    u32 format;
    u32 width;
    u32 height;
};
struct VgAttach { VgHdr hdr; u32 resourceId; u32 nrEntries; };
struct VgMemEntry { u64 addr; u32 length; u32 padding; };
struct VgSetScanout {
    VgHdr hdr;
    VgRect r;
    u32 scanoutId;
    u32 resourceId;
};
struct VgTransfer {
    VgHdr hdr;
    VgRect r;
    u64 offset;
    u32 resourceId;
    u32 padding;
};
struct VgFlush { VgHdr hdr; VgRect r; u32 resourceId; u32 padding; };
// Linux virtio_gpu_cmd_get_edid / resp_edid, rcore CmdGetEdid / RespEdid.
struct VgGetEdid { VgHdr hdr; u32 scanout; u32 padding; };
struct VgRespEdid { VgHdr hdr; u32 size; u32 padding; u8 edid[1024]; };
// Linux virtio_gpu_update_cursor / virtio_gpu_cursor_pos.  Cursor buffer has
// NO response descriptor (rcore cursor_request sends an empty in-sg list).
struct VgCursorPos { u32 scanoutId; u32 x; u32 y; u32 padding; };
struct VgUpdateCursor {
    VgHdr hdr;
    VgCursorPos pos;
    u32 resourceId;
    u32 hotX;
    u32 hotY;
    u32 padding;
};
// Linux virtio_gpu_resource_unref / detach_backing.
struct VgUnref   { VgHdr hdr; u32 resourceId; u32 padding; };
struct VgDetach  { VgHdr hdr; u32 resourceId; u32 padding; };

struct VqDesc { u64 addr; u32 len; u16 flags; u16 next; };
struct VqUsedElem { u32 id; u32 len; };

// Manual pointer arithmetic keeps the ring layout explicit instead of relying
// on struct packing across compilers.
struct VQueue {
    u16 size;
    u16 index;                  // virtqueue index (control=0, cursor=1); the
                                // value written to the notify register
    VqDesc* desc;
    volatile u16* availFlags;
    volatile u16* availIdx;
    volatile u16* availRing;
    volatile u16* usedFlags;
    volatile u16* usedIdx;
    volatile VqUsedElem* usedRing;
    volatile u16* notify;
    u16 lastUsed;
    bool broken;
};

static volatile u8* g_vc = nullptr;      // common config
static u64 g_notifyVa = 0;
static u32 g_notifyMul = 0;
static VQueue g_ctrlq{};
static VQueue g_cursorq{};          // virtqueue 1: hardware cursor commands
static u32  g_deviceFeatures = 0;   // device-specific feature bits (low dword)
static u32  g_cursorSurfacePhys = 0;
static VirtioGpuMode g_mode{};
static bool g_gpuReady = false;
static bool g_cursorReady = false;
static char g_gpuStatus[96] = "not initialised";

static u8  vc_r8(u32 off)  { return *(volatile u8*)(g_vc + off); }
static u16 vc_r16(u32 off) { return *(volatile u16*)(g_vc + off); }
static u32 vc_r32(u32 off) { return *(volatile u32*)(g_vc + off); }
static void vc_w8(u32 off, u8 v)  { *(volatile u8*)(g_vc + off) = v; }
static void vc_w16(u32 off, u16 v){ *(volatile u16*)(g_vc + off) = v; }
static void vc_w32(u32 off, u32 v){ *(volatile u32*)(g_vc + off) = v; }
static void vc_w64(u32 off, u64 v)
{
    *(volatile u32*)(g_vc + off) = (u32)v;
    *(volatile u32*)(g_vc + off + 4) = (u32)(v >> 32);
}

// Store/load ordering fence.  x86 keeps stores in order, but a write to an I/O
// port is fully serialising and also keeps the compiler honest.
static void vq_fence() { outb(0x80, 0); }

static void status_set(u8 bits)
{
    vc_w8(VC_STATUS, (u8)(vc_r8(VC_STATUS) | bits));
}

const char* VirtioGpuStatus() { return g_gpuStatus; }
bool VirtioGpuReady() { return g_gpuReady; }

// ---------------------------------------------------------------------------
// Control queue
// ---------------------------------------------------------------------------
static bool queue_setup(VQueue* q, u16 index)
{
    vc_w16(VC_QSELECT, index);
    u16 max = vc_r16(VC_QSIZE);
    if (!max) {
        format(g_gpuStatus, sizeof(g_gpuStatus), "queue %u missing", (u32)index);
        return false;
    }
    u16 size = max > 64 ? 64 : max;
    if (size < 4) size = 4;

    q->size = size;
    q->index = index;
    q->desc = (VqDesc*)kmalloc_aligned((usize)sizeof(VqDesc) * size, 4096);
    // avail: flags(2) idx(2) ring[2*size] used_event(2)
    usize availBytes = 4 + (usize)2 * size + 2;
    usize usedBytes  = 4 + (usize)sizeof(VqUsedElem) * size + 2;
    u8* avail = (u8*)kmalloc_aligned(availBytes, 4096);
    u8* used  = (u8*)kmalloc_aligned(usedBytes, 4096);
    if (!q->desc || !avail || !used) {
        format(g_gpuStatus, sizeof(g_gpuStatus), "queue memory exhausted");
        return false;
    }
    memset(q->desc, 0, (usize)sizeof(VqDesc) * size);
    memset(avail, 0, availBytes);
    memset(used, 0, usedBytes);

    q->availFlags = (volatile u16*)(avail + 0);
    q->availIdx   = (volatile u16*)(avail + 2);
    q->availRing  = (volatile u16*)(avail + 4);
    q->usedFlags  = (volatile u16*)(used + 0);
    q->usedIdx    = (volatile u16*)(used + 2);
    q->usedRing   = (volatile VqUsedElem*)(used + 4);
    q->lastUsed   = 0;
    q->broken     = false;

    vc_w16(VC_QSIZE, size);
    // The heap is identity mapped, so a virtual address is a physical one.
    vc_w64(VC_QDESC,  (u64)(usize)q->desc);
    vc_w64(VC_QAVAIL, (u64)(usize)avail);
    vc_w64(VC_QUSED,  (u64)(usize)used);
    vc_w16(VC_QENABLE, 1);

    u16 noff = vc_r16(VC_QNOFF);
    q->notify = (volatile u16*)(usize)(g_notifyVa + (u64)noff * g_notifyMul);
    return true;
}

// Two-descriptor chain: request (device reads) -> response (device writes).
static bool vq_submit(VQueue* q, void* req, u32 reqLen, void* resp, u32 respLen)
{
    if (!q->desc || q->broken)
        return false;

    q->desc[0].addr  = (u64)(usize)req;
    q->desc[0].len   = reqLen;
    q->desc[0].flags = VQ_F_NEXT;
    q->desc[0].next  = 1;
    q->desc[1].addr  = (u64)(usize)resp;
    q->desc[1].len   = respLen;
    q->desc[1].flags = VQ_F_WRITE;
    q->desc[1].next  = 0;

    u16 slot = (u16)(*q->availIdx % q->size);
    q->availRing[slot] = 0;               // head descriptor index
    vq_fence();
    *q->availIdx = (u16)(*q->availIdx + 1);
    vq_fence();
    *q->notify = q->index;                // queue index (control=0, cursor=1)

    u64 start = TimerTicks();
    while ((u16)(*q->usedIdx - q->lastUsed) == 0) {
        if (TimerTicks() - start > 300) {  // 3 s at 100 Hz
            q->broken = true;
            format(g_gpuStatus, sizeof(g_gpuStatus),
                   "queue timeout (avail=%u used=%u)",
                   (u32)*q->availIdx, (u32)*q->usedIdx);
            serial_printf("VirtIO-GPU: %s\n", g_gpuStatus);
            return false;
        }
    }
    q->lastUsed = (u16)(q->lastUsed + 1);

    // Only the device writes used->id/len; reading them is a debugging aid.
    return true;
}

// Submit one command on `q`.  When `resp` is null a scratch buffer is used and
// the device's response header is validated.  Cursor commands pass
// `checkResp=false`: like rcore's cursor_request they carry no in-sg buffer,
// so there is no response header to inspect (the device still completes the
// descriptor chain).
static bool gpu_cmd_q(VQueue* q, u32 type, const void* req, u32 reqLen,
                      void* resp, u32 respLen, bool checkResp)
{
    u8 local[512];
    if (!resp) { resp = local; respLen = sizeof(local); }
    memset(resp, 0, respLen);
    if (!vq_submit(q, (void*)req, reqLen, resp, respLen))
        return false;
    if (!checkResp)
        return true;
    u32 rtype = *(u32*)resp;
    if ((rtype & 0xFF00) == 0x1200) {     // VIRTIO_GPU_RESP_ERR_*
        format(g_gpuStatus, sizeof(g_gpuStatus), "cmd %04x rejected (%04x)",
               type, rtype);
        serial_printf("VirtIO-GPU: %s\n", g_gpuStatus);
        return false;
    }
    if ((rtype & 0xFF00) != 0x1100) {
        format(g_gpuStatus, sizeof(g_gpuStatus), "cmd %04x bad resp %04x",
               type, rtype);
        serial_printf("VirtIO-GPU: %s\n", g_gpuStatus);
        return false;
    }
    return true;
}

static bool gpu_cmd(u32 type, const void* req, u32 reqLen, void* resp, u32 respLen)
{
    return gpu_cmd_q(&g_ctrlq, type, req, reqLen, resp, respLen, true);
}

// ---------------------------------------------------------------------------
// Bring-up
// ---------------------------------------------------------------------------
static VirtioDev* find_gpu()
{
    for (int i = 0; i < g_vcount; ++i)
        if (g_vd[i].device == VIRTIO_GPU_MODERN)
            return &g_vd[i];

    // The kernel reaches this point before VirtioInit() runs, so look for the
    // device ourselves.  Bus 0 covers QEMU and every VM we care about, and
    // scanning it first keeps boot fast; fall back to a full sweep otherwise.
    for (int pass = 0; pass < 2; ++pass) {
        u32 busEnd = pass == 0 ? 1 : 256;
        for (u32 bus = 0; bus < busEnd; ++bus)
            for (u32 slot = 0; slot < 32; ++slot)
                for (u32 func = 0; func < 8; ++func) {
                    VirtioDev d;
                    if (!probe_one((u8)bus, (u8)slot, (u8)func, &d))
                        continue;
                    if (d.device != VIRTIO_GPU_MODERN)
                        continue;
                    if (g_vcount < MAX_VIRTIO) {
                        g_vd[g_vcount] = d;
                        ++g_vcount;
                        return &g_vd[g_vcount - 1];
                    }
                    return nullptr;
                }
        if (g_vcount >= MAX_VIRTIO)
            return nullptr;
    }
    return nullptr;
}

bool VirtioGpuInit(u32 wantW, u32 wantH, VirtioGpuMode* out)
{
    g_gpuReady = false;
    memset(&g_mode, 0, sizeof(g_mode));
    format(g_gpuStatus, sizeof(g_gpuStatus), "not initialised");

    VirtioDev* dev = find_gpu();
    if (!dev || !dev->commonVa) {
        format(g_gpuStatus, sizeof(g_gpuStatus), "no virtio-gpu device");
        return false;
    }
    g_vc = (volatile u8*)dev->commonVa;
    g_notifyVa = dev->notifyVa;
    g_notifyMul = dev->notifyMul ? dev->notifyMul : 4;

    serial_printf("VirtIO-GPU: common=%p notify=%p mul=%u queues=%u status=%u\n",
                  (void*)(usize)dev->commonVa, (void*)(usize)dev->notifyVa,
                  g_notifyMul, (u32)dev->numQueues, (u32)dev->status);

    // 1. Reset, then ACKNOWLEDGE + DRIVER.  The firmware's own virtio-gpu
    //    driver resets the device at ExitBootServices, so any scanout it had
    //    is already gone; taking over costs nothing.
    vc_w8(VC_STATUS, 0);
    u64 t0 = TimerTicks();
    while (vc_r8(VC_STATUS) != 0 && TimerTicks() - t0 < 100)
        vq_fence();
    if (vc_r8(VC_STATUS) != 0) {
        format(g_gpuStatus, sizeof(g_gpuStatus), "device stuck in reset (%u)",
               (u32)vc_r8(VC_STATUS));
        serial_printf("VirtIO-GPU: %s\n", g_gpuStatus);
        return false;
    }
    status_set(VIRTIO_STATUS_ACKNOWLEDGE);
    status_set(VIRTIO_STATUS_DRIVER);

    // 2. Feature negotiation.  VIRTIO_F_VERSION_1 (bit 32) is required for a
    //    modern device.  We additionally negotiate the device-specific EDID
    //    bit (VIRTIO_GPU_F_EDID = bit 1 of feature word 0) when offered, so
    //    VirtioGpuGetEdid() can read the monitor's real preferred mode.
    //    VIRGL/BLOB need the context queue and 3D capsets we do not implement,
    //    so they are deliberately left off (same choice as rcore's 2D path).
    vc_w32(VC_DFSELECT, 0);
    u32 devLo = vc_r32(VC_DF);
    vc_w32(VC_DFSELECT, 1);
    u32 devHi = vc_r32(VC_DF);
    u32 wantLo = devLo & VG_F_EDID;         // EDID if the device offers it
    g_deviceFeatures = wantLo;
    vc_w32(VC_GFSELECT, 0);
    vc_w32(VC_GF, wantLo);
    vc_w32(VC_GFSELECT, 1);
    vc_w32(VC_GF, devHi & 1u);             // VIRTIO_F_VERSION_1

    serial_printf("VirtIO-GPU: features lo=%08x hi=%08x edid=%u\n",
                  devLo, devHi, (u32)((wantLo & VG_F_EDID) != 0));

    status_set(VIRTIO_STATUS_FEATURES_OK);
    if (!(vc_r8(VC_STATUS) & VIRTIO_STATUS_FEATURES_OK)) {
        format(g_gpuStatus, sizeof(g_gpuStatus), "FEATURES_OK rejected");
        serial_printf("VirtIO-GPU: %s (status %u)\n", g_gpuStatus,
                      (u32)vc_r8(VC_STATUS));
        return false;
    }

    // 3. Control queue (index 0) carries every 2D command; cursor queue
    //    (index 1) carries UPDATE/MOVE_CURSOR.  Both are present on QEMU's
    //    virtio-gpu-pci.  A missing cursor queue is non-fatal (we just run
    //    without a hardware pointer).
    if (!queue_setup(&g_ctrlq, 0)) {
        serial_printf("VirtIO-GPU: %s\n", g_gpuStatus);
        status_set(VIRTIO_STATUS_FAILED);
        return false;
    }
    g_cursorReady = queue_setup(&g_cursorq, VG_QUEUE_CURSOR);
    serial_printf("VirtIO-GPU: cursor queue %s\n",
                  g_cursorReady ? "ready" : "absent");

    status_set(VIRTIO_STATUS_DRIVER_OK);

    // 4. Ask the display what it is actually showing.  QEMU reports the
    //    configured console size, which is authoritative: a resource larger
    //    than the scanout would simply be cropped.
    u32 dw = 0, dh = 0;
    VgHdr info{};
    info.type = VG_CMD_GET_DISPLAY_INFO;
    VgRespDisplay disp{};
    if (gpu_cmd(VG_CMD_GET_DISPLAY_INFO, &info, sizeof(info), &disp, sizeof(disp))) {
        for (int i = 0; i < 16; ++i) {
            if (disp.pmodes[i].enabled) {
                dw = disp.pmodes[i].r.w;
                dh = disp.pmodes[i].r.h;
                serial_printf("VirtIO-GPU: scanout %d %ux%u\n", i, dw, dh);
                break;
            }
        }
    } else {
        serial_printf("VirtIO-GPU: display info unavailable, using requested mode\n");
    }

    u32 w = dw, h = dh;
    if (w < 320 || h < 200 || w > 4096 || h > 4096) {
        w = (wantW >= 320 && wantW <= 4096) ? wantW : 1024;
        h = (wantH >= 200 && wantH <= 4096) ? wantH : 768;
    }
    // 8-byte alignment keeps every blit path happy.
    w &= ~7u;

    usize bytes = (usize)w * h * 4;
    u8* surface = (u8*)kmalloc_aligned(bytes, 4096);
    if (!surface) {
        format(g_gpuStatus, sizeof(g_gpuStatus),
               "surface %u KiB allocation failed", (u32)(bytes / 1024));
        serial_printf("VirtIO-GPU: %s\n", g_gpuStatus);
        return false;
    }
    memset(surface, 0, bytes);

    // 5. Create the resource, hand the guest page range to the host, bind it
    //    to scanout 0.
    VgCreate2D create{};
    create.hdr.type = VG_CMD_RESOURCE_CREATE_2D;
    create.resourceId = 1;
    create.format = VG_FORMAT_B8G8R8X8;
    create.width = w;
    create.height = h;
    if (!gpu_cmd(VG_CMD_RESOURCE_CREATE_2D, &create, sizeof(create), nullptr, 0)) {
        serial_printf("VirtIO-GPU: create 2d %ux%u failed\n", w, h);
        return false;
    }

    struct { VgAttach a; VgMemEntry e; } attach{};
    attach.a.hdr.type = VG_CMD_RESOURCE_ATTACH;
    attach.a.resourceId = create.resourceId;
    attach.a.nrEntries = 1;
    attach.e.addr = (u64)(usize)surface;
    attach.e.length = (u32)bytes;
    if (!gpu_cmd(VG_CMD_RESOURCE_ATTACH, &attach, sizeof(attach), nullptr, 0)) {
        serial_printf("VirtIO-GPU: attach backing failed\n");
        return false;
    }

    VgSetScanout scan{};
    scan.hdr.type = VG_CMD_SET_SCANOUT;
    scan.r.w = w;
    scan.r.h = h;
    scan.scanoutId = 0;
    scan.resourceId = create.resourceId;
    if (!gpu_cmd(VG_CMD_SET_SCANOUT, &scan, sizeof(scan), nullptr, 0)) {
        serial_printf("VirtIO-GPU: set scanout failed\n");
        return false;
    }

    g_mode.width = w;
    g_mode.height = h;
    g_mode.stride = w * 4;
    g_mode.surface = surface;
    g_mode.surfacePhys = (u64)(usize)surface;
    g_mode.resourceId = create.resourceId;
    g_gpuReady = true;
    format(g_gpuStatus, sizeof(g_gpuStatus), "ready %ux%u rsrc=%u",
           w, h, create.resourceId);

    if (out) *out = g_mode;
    serial_printf("VirtIO-GPU: %s surface=%p %u KiB\n", g_gpuStatus,
                  (void*)surface, (u32)(bytes / 1024));
    return true;
}

bool VirtioGpuFlush(int x, int y, int w, int h)
{
    if (!g_gpuReady)
        return false;

    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)g_mode.width)  w = (int)g_mode.width - x;
    if (y + h > (int)g_mode.height) h = (int)g_mode.height - y;
    if (w <= 0 || h <= 0)
        return true;

    VgTransfer t{};
    t.hdr.type = VG_CMD_TRANSFER_TO_HOST_2D;
    t.r.x = (u32)x; t.r.y = (u32)y;
    t.r.w = (u32)w; t.r.h = (u32)h;
    t.offset = (u64)y * g_mode.stride + (u64)x * 4;
    t.resourceId = g_mode.resourceId;
    if (!gpu_cmd(VG_CMD_TRANSFER_TO_HOST_2D, &t, sizeof(t), nullptr, 0))
        return false;

    VgFlush f{};
    f.hdr.type = VG_CMD_RESOURCE_FLUSH;
    f.r.x = (u32)x; f.r.y = (u32)y;
    f.r.w = (u32)w; f.r.h = (u32)h;
    f.resourceId = g_mode.resourceId;
    return gpu_cmd(VG_CMD_RESOURCE_FLUSH, &f, sizeof(f), nullptr, 0);
}

// ---------------------------------------------------------------------------
// Extended 2D protocol.  Wire layout + command order mirror the upstream
// implementations (Linux virtgpu_vq.c / virtgpu_display.c and rcore-os/
// virtio-drivers src/device/gpu/mod.rs::change_resolution / setup_cursor).
// ---------------------------------------------------------------------------

u32 VirtioGpuDeviceFeatures() { return g_deviceFeatures; }

// rcore change_resolution(): tear the old resource down before creating the
// new one, otherwise the host keeps a scanout bound to a resized backing.
bool VirtioGpuSetMode(u32 width, u32 height)
{
    if (!g_gpuReady || !width || !height)
        return false;
    width &= ~7u;                            // blit paths want 8-byte rows
    if (width == g_mode.width && height == g_mode.height)
        return true;

    // 1. Unbind scanout 0 (resource_id = 0 detaches it).
    VgSetScanout clear{};
    clear.hdr.type = VG_CMD_SET_SCANOUT;
    clear.scanoutId = 0;
    clear.resourceId = 0;
    gpu_cmd(VG_CMD_SET_SCANOUT, &clear, sizeof(clear), nullptr, 0);

    // 2. Detach the guest backing and release the host resource.
    VgDetach det{};
    det.hdr.type = VG_CMD_RESOURCE_DETACH;
    det.resourceId = g_mode.resourceId;
    gpu_cmd(VG_CMD_RESOURCE_DETACH, &det, sizeof(det), nullptr, 0);
    VgUnref unref{};
    unref.hdr.type = VG_CMD_RESOURCE_UNREF;
    unref.resourceId = g_mode.resourceId;
    gpu_cmd(VG_CMD_RESOURCE_UNREF, &unref, sizeof(unref), nullptr, 0);

    // 3. Reuse the old surface when it is large enough; otherwise allocate.
    usize bytes = (usize)width * height * 4;
    u8* surface = (u8*)g_mode.surface;
    if (!surface || (usize)g_mode.width * g_mode.height * 4 < bytes) {
        surface = (u8*)kmalloc_aligned(bytes, 4096);
        if (!surface) {
            format(g_gpuStatus, sizeof(g_gpuStatus),
                   "mode %ux%u surface alloc failed", width, height);
            return false;
        }
    }
    memset(surface, 0, bytes);

    // 4. CREATE_2D -> ATTACH_BACKING -> SET_SCANOUT (rcore order).
    VgCreate2D create{};
    create.hdr.type = VG_CMD_RESOURCE_CREATE_2D;
    create.resourceId = g_mode.resourceId ? g_mode.resourceId : 1;
    create.format = VG_FORMAT_B8G8R8X8;
    create.width = width;
    create.height = height;
    if (!gpu_cmd(VG_CMD_RESOURCE_CREATE_2D, &create, sizeof(create), nullptr, 0))
        return false;

    struct { VgAttach a; VgMemEntry e; } attach{};
    attach.a.hdr.type = VG_CMD_RESOURCE_ATTACH;
    attach.a.resourceId = create.resourceId;
    attach.a.nrEntries = 1;
    attach.e.addr = (u64)(usize)surface;
    attach.e.length = (u32)bytes;
    if (!gpu_cmd(VG_CMD_RESOURCE_ATTACH, &attach, sizeof(attach), nullptr, 0))
        return false;

    VgSetScanout scan{};
    scan.hdr.type = VG_CMD_SET_SCANOUT;
    scan.r.w = width;
    scan.r.h = height;
    scan.scanoutId = 0;
    scan.resourceId = create.resourceId;
    if (!gpu_cmd(VG_CMD_SET_SCANOUT, &scan, sizeof(scan), nullptr, 0))
        return false;

    g_mode.width = width;
    g_mode.height = height;
    g_mode.stride = width * 4;
    g_mode.surface = surface;
    g_mode.surfacePhys = (u64)(usize)surface;
    g_mode.resourceId = create.resourceId;
    format(g_gpuStatus, sizeof(g_gpuStatus), "ready %ux%u rsrc=%u",
           width, height, create.resourceId);
    serial_printf("VirtIO-GPU: mode set %s\n", g_gpuStatus);
    return true;
}

bool VirtioGpuGetEdid(u32 scanout, u8* out, u32 cap, u32* outLen)
{
    if (outLen) *outLen = 0;
    if (!g_gpuReady || !(g_deviceFeatures & VG_F_EDID) || !out || !cap)
        return false;
    VgGetEdid req{};
    req.hdr.type = VG_CMD_GET_EDID;
    req.scanout = scanout;
    VgRespEdid resp{};
    if (!gpu_cmd(VG_CMD_GET_EDID, &req, sizeof(req), &resp, sizeof(resp)))
        return false;
    if (resp.hdr.type != VG_RESP_OK_EDID)
        return false;
    u32 n = resp.size < sizeof(resp.edid) ? resp.size : sizeof(resp.edid);
    if (n > cap) n = cap;
    memcpy(out, resp.edid, n);
    if (outLen) *outLen = n;
    return true;
}

bool VirtioGpuSetupCursor(const u32* argb, u32 size)
{
    if (!g_gpuReady || !g_cursorReady || !argb)
        return false;
    if (size == 0 || size > VG_CURSOR_SIZE)
        size = VG_CURSOR_SIZE;
    usize bytes = (usize)size * size * 4;

    u8* surface = (u8*)kmalloc_aligned(bytes, 4096);
    if (!surface)
        return false;
    memcpy(surface, argb, (usize)size * size * 4);

    // CREATE_2D(cursor) -> ATTACH_BACKING -> TRANSFER_TO_HOST_2D.
    VgCreate2D create{};
    create.hdr.type = VG_CMD_RESOURCE_CREATE_2D;
    create.resourceId = VG_RESOURCE_CURSOR;
    create.format = VG_FORMAT_B8G8R8X8;
    create.width = size;
    create.height = size;
    if (!gpu_cmd(VG_CMD_RESOURCE_CREATE_2D, &create, sizeof(create), nullptr, 0)) {
        return false;
    }
    struct { VgAttach a; VgMemEntry e; } attach{};
    attach.a.hdr.type = VG_CMD_RESOURCE_ATTACH;
    attach.a.resourceId = VG_RESOURCE_CURSOR;
    attach.a.nrEntries = 1;
    attach.e.addr = (u64)(usize)surface;
    attach.e.length = (u32)bytes;
    if (!gpu_cmd(VG_CMD_RESOURCE_ATTACH, &attach, sizeof(attach), nullptr, 0)) {
        return false;
    }
    VgTransfer up{};
    up.hdr.type = VG_CMD_TRANSFER_TO_HOST_2D;
    up.r.w = size; up.r.h = size;
    up.resourceId = VG_RESOURCE_CURSOR;
    if (!gpu_cmd(VG_CMD_TRANSFER_TO_HOST_2D, &up, sizeof(up), nullptr, 0)) {
        return false;
    }

    g_cursorSurfacePhys = (u64)(usize)surface;

    // UPDATE_CURSOR goes on the cursor queue with no response buffer.
    VgUpdateCursor cur{};
    cur.hdr.type = VG_CMD_UPDATE_CURSOR;
    cur.pos.scanoutId = 0;
    cur.resourceId = VG_RESOURCE_CURSOR;
    if (!gpu_cmd_q(&g_cursorq, VG_CMD_UPDATE_CURSOR, &cur, sizeof(cur),
                   nullptr, 0, false)) {
        return false;
    }
    return true;
}

bool VirtioGpuMoveCursor(int x, int y)
{
    if (!g_cursorReady || !g_gpuReady)
        return false;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    VgUpdateCursor cur{};
    cur.hdr.type = VG_CMD_MOVE_CURSOR;
    cur.pos.scanoutId = 0;
    cur.pos.x = (u32)x;
    cur.pos.y = (u32)y;
    cur.resourceId = VG_RESOURCE_CURSOR;
    return gpu_cmd_q(&g_cursorq, VG_CMD_MOVE_CURSOR, &cur, sizeof(cur),
                     nullptr, 0, false);
}

void VirtioSummary(char* out, usize cap)
{
    if (!out || cap < 2) return;
    if (!g_vcount) { format(out, cap, "no virtio devices"); return; }
    usize n = 0;
    for (int i = 0; i < g_vcount && n + 32 < cap; ++i) {
        // Prepend "  " per line for the shell output.
        out[n++] = ' '; out[n++] = ' ';
        for (const char* p = g_vd[i].line; *p && n + 2 < cap; ++p) out[n++] = *p;
        if (i + 1 < g_vcount && n + 2 < cap) { out[n++] = '\n'; }
    }
    // Driver state for the display device, if we bound it.
    if (n + 40 < cap) {
        out[n++] = '\n'; out[n++] = ' '; out[n++] = ' ';
        const char* tag = "virtio-gpu: ";
        while (*tag && n + 2 < cap) out[n++] = *tag++;
        for (const char* p = g_gpuStatus; *p && n + 2 < cap; ++p) out[n++] = *p;
    }
    out[n] = 0;
}
