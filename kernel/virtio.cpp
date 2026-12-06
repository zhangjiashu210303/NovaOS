#include "virtio.h"
#include "paging.h"
#include "format.h"
#include "serial.h"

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
            else if (cfgType == 2) { d->notifyPhys = phys; d->notifyVa = (u64)map_bar(phys, length); }
            else if (cfgType == 4) { d->devPhys = phys; d->devVa = (u64)map_bar(phys, length); }
        }
        cap = next;
    }
    return d->commonVa != 0;
}

bool VirtioInit()
{
    g_vcount = 0;
    for (u32 bus = 0; bus < 256 && g_vcount < MAX_VIRTIO; ++bus)
        for (u32 slot = 0; slot < 32 && g_vcount < MAX_VIRTIO; ++slot)
            for (u32 func = 0; func < 8 && g_vcount < MAX_VIRTIO; ++func) {
                u32 id = pci_read((u8)bus, (u8)slot, (u8)func, 0);
                u16 vendor = (u16)(id & 0xFFFF), device = (u16)(id >> 16);
                if (vendor != 0x1AF4) continue;   // Red Hat / VirtIO
                if (device < 0x1000 || device > 0x107F) continue;

                VirtioDev& d = g_vd[g_vcount];
                d.vendor = vendor; d.device = device;
                d.bus = (u8)bus; d.slot = (u8)slot; d.func = (u8)func;
                d.numQueues = 0; d.devFeaturesLo = 0; d.status = 0;
                d.commonPhys = d.notifyPhys = d.devPhys = 0;
                d.commonVa = d.notifyVa = d.devVa = 0;

                parse_caps((u8)bus, (u8)slot, (u8)func, &d);

                // Read-only peek at the common config: how many queues and
                // which feature bits the device offers.
                if (d.commonVa) {
                    volatile u8* c = (volatile u8*)d.commonVa;
                    d.numQueues = (u16)(c[0x12] | (c[0x13] << 8));
                    d.devFeaturesLo = (u32)c[0] | ((u32)c[1] << 8) |
                                      ((u32)c[2] << 16) | ((u32)c[3] << 24);
                    d.status = c[0x14];
                }

                // Enable MMIO decoding + bus mastering so the device is usable.
                u32 cmd = pci_read((u8)bus, (u8)slot, (u8)func, 4);
                pci_write((u8)bus, (u8)slot, (u8)func, 4, cmd | 0x7);

                format(d.line, sizeof(d.line),
                       "%s [%04x:%04x] %uq cfg@%08x%08x notify@%08x%08x st=%u",
                       virtio_kind(device), vendor, device, (u32)d.numQueues,
                       (u32)(d.commonPhys >> 32), (u32)d.commonPhys,
                       (u32)(d.notifyPhys >> 32), (u32)d.notifyPhys, (u32)d.status);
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
    out[n] = 0;
}
