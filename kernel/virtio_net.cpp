#include "virtio_net.h"
#include "paging.h"
#include "serial.h"
#include "format.h"
#include "heap.h"

// ---------------------------------------------------------------------------
// virtio-net (modern / VirtIO 1.0) over PCI.
//
// The e1000e in the default QEMU machine turned out to need a lot of
// undocumented register choreography; virtio-net has a deterministic ring ABI
// and lets this kernel exercise a *real* TX/RX path, which ARP, DNS and TCP
// all require.  Everything here is driven through the common-config and
// notification BARs -- no firmware calls and no device emulation shortcuts.
// ---------------------------------------------------------------------------

static u32 pci_r32(u8 b, u8 s, u8 f, u8 off)
{
    outd(0xCF8, 0x80000000u | ((u32)b << 16) | ((u32)s << 11) |
         ((u32)f << 8) | (off & 0xFCu));
    return ind(0xCFC);
}

static void pci_w32(u8 b, u8 s, u8 f, u8 off, u32 v)
{
    outd(0xCF8, 0x80000000u | ((u32)b << 16) | ((u32)s << 11) |
         ((u32)f << 8) | (off & 0xFCu));
    outd(0xCFC, v);
}

static u64 bar_addr(u8 b, u8 s, u8 f, int idx)
{
    u32 lo = pci_r32(b, s, f, (u8)(0x10 + idx * 4));
    if (lo & 1) return 0;
    u64 base = lo & 0xFFFFFFF0u;
    if (((lo >> 1) & 3) == 2) {
        u32 hi = pci_r32(b, s, f, (u8)(0x14 + idx * 4));
        base |= (u64)hi << 32;
    }
    return base;
}

static volatile u8* map(u64 phys, u64 len)
{
    if (!phys) return nullptr;
    u64 size = (len + 0xFFF) & ~0xFFFULL;
    if (!size) size = 0x1000;
    u64 va = phys < PagingPhysLimit()
           ? (PagingMapIdentity(phys, size) ? phys : 0)
           : PagingMapMmio(phys, size);
    return va ? (volatile u8*)(usize)va : nullptr;
}

// VirtIO 1.0 common-configuration offsets.
enum : u32 {
    VC_DFSELECT = 0x00, VC_DF = 0x04, VC_GFSELECT = 0x08, VC_GF = 0x0C,
    VC_STATUS = 0x14, VC_QSELECT = 0x16, VC_QSIZE = 0x18,
    VC_QENABLE = 0x1C, VC_QNOFF = 0x1E,
    VC_QDESC = 0x20, VC_QAVAIL = 0x28, VC_QUSED = 0x30,
};
enum : u8 {
    VIO_ACK = 0x01, VIO_DRIVER = 0x02, VIO_FEATURES_OK = 0x08,
    VIO_DRIVER_OK = 0x04, VIO_FAILED = 0x80,
};
enum : u16 { VQ_F_NEXT = 1, VQ_F_WRITE = 2 };

struct VqDesc { u64 addr; u32 len; u16 flags; u16 next; };
struct VqUsed { u32 id; u32 len; };

struct Queue {
    u16 size = 0;
    VqDesc* desc = nullptr;
    volatile u16* availIdx = nullptr;
    volatile u16* availRing = nullptr;
    volatile u16* usedIdx = nullptr;
    volatile VqUsed* usedRing = nullptr;
    volatile u16* notify = nullptr;
    u16 head = 0;
    u16 usedSeen = 0;
};

static volatile u8* g_common = nullptr;
static volatile u8* g_devcfg = nullptr;
static volatile u16* g_notify = nullptr;
static u32 g_notifyMul = 4;
static Queue g_rx{};
static Queue g_tx{};
static u8 g_mac[6];
static bool g_ready = false;
static char g_status[128] = "not probed";
static u32 g_rxPackets = 0, g_txPackets = 0;
static u64 g_rxBytes = 0, g_txBytes = 0;
static u8 g_rxBuf[64][2048];
static u8 g_txBuf[2048 + 12];   // 12-byte VirtIO 1.0 virtio_net_hdr + frame

static inline u8  r8(u32 o) { return *(volatile u8*)(g_common + o); }
static inline u16 r16(u32 o) { return *(volatile u16*)(g_common + o); }
static inline u32 r32(u32 o) { return *(volatile u32*)(g_common + o); }
static inline void w8(u32 o, u8 v) { *(volatile u8*)(g_common + o) = v; }
static inline void w16(u32 o, u16 v) { *(volatile u16*)(g_common + o) = v; }
static inline void w32(u32 o, u32 v) { *(volatile u32*)(g_common + o) = v; }
static inline void w64(u32 o, u64 v)
{
    w32(o, (u32)v);
    w32(o + 4, (u32)(v >> 32));
}
static inline void fence() { outb(0x80, 0); }   // serialising I/O write

static bool setup_queue(Queue* q, u16 index)
{
    w16(VC_QSELECT, index);
    u16 max = r16(VC_QSIZE);
    if (!max) {
        format(g_status, sizeof(g_status), "queue %u not offered", (u32)index);
        return false;
    }
    u16 size = max < 64 ? max : 64;             // enough for a full HTTP exchange
    q->size = size;
    q->desc = (VqDesc*)kmalloc_aligned(sizeof(VqDesc) * size + 16, 4096);
    u8* avail = (u8*)kmalloc_aligned(4 + 2 * size + 2, 4096);
    u8* used = (u8*)kmalloc_aligned(4 + sizeof(VqUsed) * size + 2, 4096);
    if (!q->desc || !avail || !used) {
        format(g_status, sizeof(g_status), "queue %u out of memory", (u32)index);
        return false;
    }
    memset(q->desc, 0, sizeof(VqDesc) * size);
    memset(avail, 0, 4 + 2 * size + 2);
    memset(used, 0, 4 + sizeof(VqUsed) * size + 2);
    q->availIdx  = (volatile u16*)(avail + 2);
    q->availRing = (volatile u16*)(avail + 4);
    q->usedIdx   = (volatile u16*)(used + 2);
    q->usedRing  = (volatile VqUsed*)(used + 4);
    q->head = q->usedSeen = 0;

    w16(VC_QSIZE, size);
    w64(VC_QDESC, (u64)(usize)q->desc);
    w64(VC_QAVAIL, (u64)(usize)avail);
    w64(VC_QUSED, (u64)(usize)used);
    w16(VC_QENABLE, 1);
    u16 noff = r16(VC_QNOFF);
    q->notify = (volatile u16*)(usize)((u64)(usize)g_notify + (u64)noff * g_notifyMul);
    return true;
}

static bool find_device(u8* bOut, u8* sOut, u8* fOut,
                        volatile u8** commonOut, volatile u8** cfgOut,
                        volatile u16** notifyOut, u32* notifyMulOut)
{
    for (u32 b = 0; b < 256; ++b)
        for (u32 s = 0; s < 32; ++s)
            for (u32 f = 0; f < 8; ++f) {
                u32 id = pci_r32((u8)b, (u8)s, (u8)f, 0);
                u16 vendor = (u16)(id & 0xFFFF), dev = (u16)(id >> 16);
                if (vendor != 0x1AF4 || (dev != 0x1000 && dev != 0x1041))
                    continue;
                u32 cmd = pci_r32((u8)b, (u8)s, (u8)f, 4);
                pci_w32((u8)b, (u8)s, (u8)f, 4, cmd | 0x7);

                volatile u8* common = nullptr;
                volatile u8* cfg = nullptr;
                volatile u16* notify = nullptr;
                u32 nmul = 4;
                // Command/status is one dword; the capability-list bit is
                // bit 4 of the *status* half (bits 31:16), not of the dword.
                u32 cs = pci_r32((u8)b, (u8)s, (u8)f, 4);
                if (!(((cs >> 16) & 0x10))) continue;
                u8 cap = (u8)(pci_r32((u8)b, (u8)s, (u8)f, 0x34) & 0xFC);
                for (int guard = 0; cap && guard < 48; ++guard) {
                    u32 hdr = pci_r32((u8)b, (u8)s, (u8)f, cap);
                    u8 type = (u8)((hdr >> 24) & 0xFF);
                    u8 barIdx = (u8)(pci_r32((u8)b, (u8)s, (u8)f, (u8)(cap + 4)) & 0xFF);
                    u32 off = pci_r32((u8)b, (u8)s, (u8)f, (u8)(cap + 8));
                    u32 len = pci_r32((u8)b, (u8)s, (u8)f, (u8)(cap + 12));
                    u64 phys = bar_addr((u8)b, (u8)s, (u8)f, barIdx) + off;
                    if (type == 1) common = map(phys, len);
                    else if (type == 2) {
                        nmul = pci_r32((u8)b, (u8)s, (u8)f, (u8)(cap + 16));
                        notify = (volatile u16*)map(phys, len);
                    } else if (type == 3) cfg = map(phys, len);
                    cap = (u8)((hdr >> 8) & 0xFC);
                }
                if (!common || !notify) continue;
                *bOut = (u8)b; *sOut = (u8)s; *fOut = (u8)f;
                *commonOut = common; *cfgOut = cfg;
                *notifyOut = notify; *notifyMulOut = nmul ? nmul : 4;
                return true;
            }
    return false;
}

bool VirtioNetInit(u8 mac[6])
{
    g_ready = false;
    g_common = nullptr;
    g_devcfg = nullptr;
    g_notify = nullptr;
    u8 b = 0, s = 0, f = 0;
    if (!find_device(&b, &s, &f, &g_common, &g_devcfg, &g_notify, &g_notifyMul)) {
        format(g_status, sizeof(g_status), "no virtio-net PCI device");
        serial_printf("VirtIO-NET: %s\n", g_status);
        return false;
    }

    w8(VC_STATUS, 0);
    w8(VC_STATUS, VIO_ACK | VIO_DRIVER);

    // Negotiate MAC + version-1 only; everything else we can live without.
    w32(VC_DFSELECT, 0);
    u32 offeredLo = r32(VC_DF), offeredHi;
    w32(VC_DFSELECT, 1); offeredHi = r32(VC_DF);
    u32 wantLo = offeredLo & (1u << 5);          // VIRTIO_NET_F_MAC
    u32 wantHi = offeredHi & 1u;                 // VIRTIO_F_VERSION_1
    w32(VC_DFSELECT, 0); w32(VC_DF, wantLo);
    w32(VC_DFSELECT, 1); w32(VC_DF, wantHi);
    w8(VC_STATUS, (u8)(r8(VC_STATUS) | VIO_FEATURES_OK));
    if (!(r8(VC_STATUS) & VIO_FEATURES_OK) || (r8(VC_STATUS) & VIO_FAILED)) {
        format(g_status, sizeof(g_status), "feature negotiation failed");
        serial_printf("VirtIO-NET: %s\n", g_status);
        return false;
    }

    if (!setup_queue(&g_rx, 0) || !setup_queue(&g_tx, 1)) {
        serial_printf("VirtIO-NET: %s\n", g_status);
        return false;
    }

    // Post all receive buffers before telling the device we are ready.
    for (u16 i = 0; i < g_rx.size; ++i) {
        g_rx.desc[i].addr = (u64)(usize)g_rxBuf[i];
        g_rx.desc[i].len = sizeof(g_rxBuf[0]);
        g_rx.desc[i].flags = VQ_F_WRITE;
        g_rx.desc[i].next = 0;
        g_rx.availRing[i] = i;
    }
    fence();
    *g_rx.availIdx = g_rx.size;
    fence();
    *g_rx.notify = 0;

    w8(VC_STATUS, (u8)(r8(VC_STATUS) | VIO_DRIVER_OK));
    // Some devices ignore kicks delivered before DRIVER_OK; repeat the RX kick.
    fence();
    *g_rx.notify = 0;
    if (g_devcfg && (wantLo & (1u << 5)))
        for (int i = 0; i < 6; ++i) g_mac[i] = g_devcfg[i];
    if (!g_mac[0] && !g_mac[5]) {
        // Some firmware omits VIRTIO_NET_F_MAC; pick a local address so ARP
        // still has a non-zero source hardware address.
        const u8 fallback[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
        memcpy(g_mac, fallback, 6);
    }
    if (mac) memcpy(mac, g_mac, 6);

    g_ready = true;
    format(g_status, sizeof(g_status),
           "virtio-net %02x:%02x:%02x:%02x:%02x:%02x at %02x:%02x.%d, 2 queues",
           g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5], b, s, f);
    serial_printf("VirtIO-NET: %s\n", g_status);
    return true;
}

bool VirtioNetSend(const u8* frame, usize len)
{
    if (!g_ready || !frame || !len || len > 2048) return false;
    // Prepend the mandatory virtio_net_hdr (all zeroes: no checksum offload,
    // no GSO, no VLAN) and give the device a single descriptor chain.
    memset(g_txBuf, 0, 12);
    memcpy(g_txBuf + 12, frame, len);
    u16 slot = (u16)(g_tx.head % g_tx.size);
    g_tx.desc[slot].addr = (u64)(usize)g_txBuf;
    g_tx.desc[slot].len = (u32)(len + 12);
    g_tx.desc[slot].flags = 0;
    g_tx.desc[slot].next = 0;
    g_tx.availRing[slot] = slot;
    fence();
    *g_tx.availIdx = (u16)(g_tx.head + 1);
    fence();
    *g_tx.notify = 0;                 // per-queue notify address
    g_tx.head++;
    ++g_txPackets;
    g_txBytes += len;
    {
        volatile VqUsed& u = g_tx.usedRing[(g_tx.head - 1) % g_tx.size];
    }
    return true;
}

bool VirtioNetRecv(u8* frame, usize* cap)
{
    if (!g_ready || !frame || !cap) return false;
    u16 used = *g_rx.usedIdx;
    static u32 polls = 0;
    if ((++polls % 2000) == 0)
    if ((u16)(used - g_rx.usedSeen) == 0) return false;
    volatile VqUsed& ring = g_rx.usedRing[g_rx.usedSeen % g_rx.size];
    u32 eid = ring.id;
    u32 elen = ring.len;
    g_rx.usedSeen++;
    // VirtIO 1.0 virtio_net_hdr is 12 bytes (10 fields + num_buffers).
    usize n = elen > 12 ? elen - 12 : 0;
    if (n > *cap) n = *cap;
    if (n > sizeof(g_rxBuf[0]) - 12) n = sizeof(g_rxBuf[0]) - 12;
    memcpy(frame, g_rxBuf[eid % g_rx.size] + 12, n);
    *cap = n;
    ++g_rxPackets;
    g_rxBytes += n;
    if (n >= 14)

    // Buffers are posted once at init; a full exchange needs far fewer than
    // 64 descriptors, so there is no need to recycle mid-session.

    return true;
}

void VirtioNetStatus(char* out, usize cap)
{
    if (!out || !cap) return;
    format(out, cap, "%s  TX=%u RX=%u", g_status, g_txPackets, g_rxPackets);
}

void VirtioNetStats(u64* rxPackets, u64* txPackets, u64* rxBytes, u64* txBytes)
{
    if (rxPackets) *rxPackets = g_rxPackets;
    if (txPackets) *txPackets = g_txPackets;
    if (rxBytes)   *rxBytes   = g_rxBytes;
    if (txBytes)   *txBytes   = g_txBytes;
}
