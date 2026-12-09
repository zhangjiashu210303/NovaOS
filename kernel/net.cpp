#include "net.h"
#include "paging.h"
#include "format.h"
#include "serial.h"
#include "idt.h"
#include "types.h"
#include "virtio_net.h"

// ---------------------------------------------------------------------------
// Network stack.  The NIC is detected over PCI and its BAR0 is identity-mapped
// so MMIO register programming works from kernel virtual addresses.  Frames
// are emitted through a polled TX path; a full RX/IRQ pipeline is future work.
// ---------------------------------------------------------------------------
static const int MAX_NET = 4;
static NetDevice g_devs[MAX_NET];
static int g_count = 0;
static volatile u32* g_mmio = nullptr;      // active e1000 register window
static volatile u16* g_rtl = nullptr;       // active RTL8139 I/O window
static bool g_isE1000 = false;
static bool g_useVirtio = false;

static u32 pci32(u8 bus, u8 slot, u8 func, u8 off)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (off & 0xFCu);
    outd(0xCF8, addr);
    return ind(0xCFC);
}

static void pci_set32(u8 bus, u8 slot, u8 func, u8 off, u32 value)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (off & 0xFCu);
    outd(0xCF8, addr);
    outd(0xCFC, value);
}

static u64 bar_addr(u8 bus, u8 slot, u8 func, u8 bar)
{
    u32 lo = pci32(bus, slot, func, (u8)(0x10 + bar * 4));
    if (lo & 1) return lo & 0xFFFFFFFCu;    // I/O space
    // Bits 2:1 encode the memory BAR type: 00 = 32-bit, 10 = 64-bit.
    // For 32-bit BARs the following dword belongs to the NEXT bar.
    if (((lo >> 1) & 3) == 2) {
        u32 hi = pci32(bus, slot, func, (u8)(0x14 + bar * 4));
        return ((u64)hi << 32) | (lo & 0xFFFFFFF0u);
    }
    return lo & 0xFFFFFFF0u;
}

static const char* nic_name(u16 vendor, u16 device)
{
    if (vendor == 0x8086 && device == 0x100e) return "Intel PRO/1000 MT (e1000)";
    if (vendor == 0x8086 && device == 0x100f) return "Intel PRO/1000 PT (e1000)";
    if (vendor == 0x8086 && device == 0x10d3) return "Intel 82574L (e1000)";
    if (vendor == 0x10ec && device == 0x8139) return "Realtek RTL8139";
    if (vendor == 0x8086 && device == 0x1539) return "Intel I211 (igb)";
    return "Ethernet controller";
}

// e1000 register offsets.
enum {
    E1000_CTRL = 0x0000 / 4, E1000_STATUS = 0x0008 / 4,
    E1000_EECD = 0x0014 / 4, E1000_RAL = 0x0054 / 4,
    E1000_RAH = 0x0058 / 4,  E1000_TDBAL = 0x3800 / 4,
    E1000_TDBAH = 0x3804 / 4, E1000_TDLEN = 0x3808 / 4,
    E1000_TDH = 0x3810 / 4,  E1000_TDT = 0x3818 / 4,
    E1000_TCTL = 0x0400 / 4, E1000_TIPG = 0x0410 / 4,
    E1000_RDBAL = 0x2800 / 4, E1000_RDBAH = 0x2804 / 4,
    E1000_RDLEN = 0x2808 / 4, E1000_RDH = 0x2810 / 4,
    E1000_RDT = 0x2818 / 4, E1000_RCTL = 0x0100 / 4,
};

#define RX_DESC_COUNT 32u
alignas(16) static u8 g_rxBuf[RX_DESC_COUNT][2048];
alignas(16) static u8 g_rxDesc[RX_DESC_COUNT * 16];

static const char* net_strchr(const char* s, char c)
{
    while (*s && *s != c) ++s;
    return *s ? s : nullptr;
}

// EEPROM (93C46/56) access bits in EECD.  After a hardware reset RAL/RAH are
// not guaranteed to hold a station address: QEMU leaves them zero until the
// driver clocks the serial EEPROM.  A zero MAC means the RX filter rejects
// every unicast frame, so ARP replies never arrive even though TX works.
enum : u32 {
    EECD_SK = 1u << 0, EECD_CS = 1u << 1, EECD_DI = 1u << 2, EECD_DO = 1u << 3,
};

static u16 e1000_eeprom_read(volatile u32* regs, u8 addr)
{
    volatile u32* eecd = regs + E1000_EECD;
    // 24-bit command: start bit, opcode 2 (READ), 6-bit word address.
    u32 cmd = (1u << 23) | (2u << 21) | ((u32)addr << 15);
    u32 v = *eecd & ~(EECD_SK | EECD_CS | EECD_DI);
    *eecd = v | EECD_CS;                       // chip select
    io_wait();
    for (int i = 23; i >= 0; --i) {
        v &= ~(EECD_SK | EECD_DI);
        if (cmd & (1u << i)) v |= EECD_DI;
        *eecd = v;
        io_wait();
        *eecd = v | EECD_SK;                   // rising edge clocks the bit
        io_wait();
    }
    v &= ~EECD_DI;
    u16 word = 0;
    for (int i = 0; i < 16; ++i) {
        v &= ~EECD_SK;
        *eecd = v;
        io_wait();
        *eecd = v | EECD_SK;
        io_wait();
        word = (u16)((word << 1) | ((*eecd & EECD_DO) ? 1u : 0u));
    }
    v &= ~(EECD_SK | EECD_CS);
    *eecd = v;
    return word;
}

static void e1000_read_mac(volatile u32* regs, u8* mac)
{
    // The first three EEPROM words hold the 6-byte MAC in little-endian word
    // order.  Keep RAL/RAH from EEPROM too: the hardware compares received
    // destination addresses against those registers, not against our variable.
    u16 w0 = e1000_eeprom_read(regs, 0);
    u16 w1 = e1000_eeprom_read(regs, 1);
    u16 w2 = e1000_eeprom_read(regs, 2);
    if ((w0 | w1 | w2) == 0) {
        // QEMU firmware may leave the serial EEPROM uninitialised; fall back
        // to a locally administered address so RX still has a valid filter.
        w0 = 0x5452; w1 = 0x1200; w2 = 0x5634;   // 52:54:00:12:34:56
    }
    mac[0] = (u8)w0; mac[1] = (u8)(w0 >> 8);
    mac[2] = (u8)w1; mac[3] = (u8)(w1 >> 8);
    mac[4] = (u8)w2; mac[5] = (u8)(w2 >> 8);
    u32 lo = (u32)w0 | ((u32)w1 << 16);
    u32 hi = (u32)w2 | (1u << 31);              // address valid
    regs[E1000_RAL] = lo;
    regs[E1000_RAH] = hi;
}

static bool e1000_init(volatile u32* regs, u8* mac)
{
    regs[E1000_CTRL] |= (1u << 4) | (1u << 5);   // ASDE, SLU
    for (int i = 0; i < 1000; ++i) io_wait();
    regs[E1000_CTRL] |= (1u << 1);                // RST
    for (int i = 0; i < 1000; ++i) io_wait();
    // RST self-clears and resets CTRL, so SLU must be re-asserted afterwards.
    // Without SLU the link stays down and the MAC drops every transmitted frame.
    regs[E1000_CTRL] = (1u << 1) | (1u << 4) | (1u << 5);
    for (int i = 0; i < 5000; ++i) io_wait();
    e1000_read_mac(regs, mac);
    // Inter-packet gap and TX control (enable, pad short packets).
    regs[E1000_TIPG] = (10 << 0) | (4 << 10) | (6 << 20);
    regs[E1000_TCTL] = (1u << 1) | (1u << 3) | (0x10u << 12);

    // Receive ring: 32 x 2 KiB buffers, all below 4 GiB so the physical
    // address written into the descriptor is also the identity virtual one.
    memset(g_rxDesc, 0, sizeof(g_rxDesc));
    for (u32 i = 0; i < RX_DESC_COUNT; ++i) {
        u64 phys = (u64)(usize)g_rxBuf[i];
        volatile u32* d = (volatile u32*)(g_rxDesc + i * 16);
        d[0] = (u32)phys;
        d[1] = (u32)(phys >> 32);
        d[2] = 2048;
        d[3] = 0;
    }
    u64 descPhys = (u64)(usize)g_rxDesc;
    regs[E1000_RDBAL] = (u32)descPhys;
    regs[E1000_RDBAH] = (u32)(descPhys >> 32);
    regs[E1000_RDLEN] = RX_DESC_COUNT * 16;
    regs[E1000_RDH] = 0;
    regs[E1000_RDT] = RX_DESC_COUNT - 1;
    regs[E1000_RCTL] = (1u << 1) | (1u << 4) | (1u << 15);   // EN | PROMISC | BAM
    return true;
}

static void rtl_read_mac(volatile u16* io, u8* mac)
{
    for (int i = 0; i < 6; ++i) mac[i] = (u8)(io[i] & 0xFF);
}

static void rtl_init(volatile u16* io, u8* mac)
{
    io[0x00 / 2] = 0x00C0;                        // software reset
    for (int i = 0; i < 1000; ++i) io_wait();
    rtl_read_mac(io, mac);
    io[0x4C / 2] = 0x000F;                        // accept all + multicast
}

bool NetInit()
{
    g_count = 0;
    // Prefer virtio-net: its ring ABI gives us a deterministic, real TX/RX
    // path.  e1000e remains the fallback for machines without virtio.
    u8 vmac[6];
    if (VirtioNetInit(vmac)) {
        NetDevice& d = g_devs[g_count];
        memset(&d, 0, sizeof(d));
        d.name = "VirtIO network device";
        d.vendor = 0x1AF4; d.device = 0x1000;
        memcpy(d.mac, vmac, 6);
        d.ip[0] = 10; d.ip[1] = 0; d.ip[2] = 2; d.ip[3] = 15;
        d.linkUp = true;
        ++g_count;
        g_useVirtio = true;
        return true;
    }
    g_mmio = nullptr;
    g_rtl = nullptr;
    for (u32 bus = 0; bus < 256 && g_count < MAX_NET; ++bus)
        for (u32 slot = 0; slot < 32 && g_count < MAX_NET; ++slot)
            for (u32 func = 0; func < 8 && g_count < MAX_NET; ++func) {
                u32 id = pci32((u8)bus, (u8)slot, (u8)func, 0);
                u16 vendor = (u16)(id & 0xFFFF), device = (u16)(id >> 16);
                if (!vendor || vendor == 0xFFFF) continue;
                u32 cls = pci32((u8)bus, (u8)slot, (u8)func, 8) >> 16;
                if ((cls >> 8) != 0x02 || (cls & 0xF0) != 0x00) continue;
                bool e1000 = (vendor == 0x8086 &&
                              (device == 0x100e || device == 0x100f || device == 0x10d3));
                bool rtl = (vendor == 0x10ec && device == 0x8139);
                if (!e1000 && !rtl) continue;

                pci_set32((u8)bus, (u8)slot, (u8)func, 4,
                          pci32((u8)bus, (u8)slot, (u8)func, 4) | 0x7);
                u64 bar = bar_addr((u8)bus, (u8)slot, (u8)func, 0);
                if (!bar) continue;
                bool ioSpace = (bar & 1) != 0;
                u64 mmio = bar & ~1ULL;
                // 64-bit BARs above the canonical limit cannot be identity
                // mapped -- the CPU faults before the page walk.  Use the
                // higher-half window for those, identity for low BARs.
                u64 vaddr = mmio < PagingPhysLimit()
                          ? (PagingMapIdentity(mmio, 0x1000) ? mmio : 0)
                          : PagingMapMmio(mmio, 0x1000);
                if (!vaddr) continue;

                NetDevice& d = g_devs[g_count];
                memset(&d, 0, sizeof(d));
                d.vendor = vendor; d.device = device;
                d.bus = (u8)bus; d.slot = (u8)slot; d.func = (u8)func;
                d.mmioBase = vaddr;
                d.irqLine = (u16)(pci32((u8)bus, (u8)slot, (u8)func, 0x3C) & 0xFF);
                d.name = nic_name(vendor, device);
                d.ip[0] = 10; d.ip[1] = 0; d.ip[2] = 2; d.ip[3] = (u8)(15 + g_count);
                if (e1000) {
                    volatile u32* regs = (volatile u32*)(usize)vaddr;
                    d.linkUp = e1000_init(regs, d.mac);
                    if (!g_mmio) { g_mmio = regs; g_isE1000 = true; }
                } else {
                    volatile u16* io = (volatile u16*)(usize)vaddr;
                    rtl_init(io, d.mac);
                    if (!g_rtl && ioSpace) { g_rtl = io; g_isE1000 = false; }
                }
                serial_printf("Net: %s [%04x:%04x] MAC=%02x:%02x:%02x:%02x:%02x:%02x "
                              "BAR=%p IRQ=%u\n", d.name, vendor, device,
                              d.mac[0], d.mac[1], d.mac[2], d.mac[3], d.mac[4], d.mac[5],
                              (void*)vaddr, (u32)d.irqLine);
                ++g_count;
            }
    if (!g_count)
        serial_printf("Net: no supported NIC found (ARP/IP/UDP stack ready)\n");
    return g_count > 0;
}

int NetDeviceCount() { return g_count; }
const NetDevice* NetDeviceAt(int i) { return i >= 0 && i < g_count ? &g_devs[i] : nullptr; }

void NetStatus(char* out, usize cap)
{
    char line[160];
    usize o = 0;
    format(line, sizeof(line), "NICs: %d\n", g_count);
    for (usize i = 0; i < strlen(line) && o + 1 < cap; ++i) out[o++] = line[i];
    for (int i = 0; i < g_count; ++i) {
        NetDevice& d = g_devs[i];
        format(line, sizeof(line), "  %s  MAC %02x:%02x:%02x:%02x:%02x:%02x  "
               "IP %u.%u.%u.%u  %s\n", d.name,
               d.mac[0], d.mac[1], d.mac[2], d.mac[3], d.mac[4], d.mac[5],
               d.ip[0], d.ip[1], d.ip[2], d.ip[3], d.linkUp ? "link up" : "down");
        for (usize k = 0; k < strlen(line) && o + 1 < cap; ++k) out[o++] = line[k];
    }
    if (g_useVirtio) {
        char v[160];
        VirtioNetStatus(v, sizeof(v));
        format(line, sizeof(line), "  %s  IP 10.0.2.15  link up\n", v);
        for (usize k = 0; k < strlen(line) && o + 1 < cap; ++k) out[o++] = line[k];
    }
    out[o] = 0;
}

// ---------------------------------------------------------------------------
// Protocol helpers
// ---------------------------------------------------------------------------
// Frame fields are already written byte-by-byte in network order below;
// swapping them again here silently corrupted every port and length field.
static u16 be16(u16 v) { return v; }

u16 NetChecksum(const u8* data, usize len)
{
    u32 sum = 0;
    usize i = 0;
    for (; i + 1 < len; i += 2) sum += ((u32)data[i] << 8) | data[i + 1];
    if (i < len) sum += (u32)data[i] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)(~sum & 0xFFFF);
}

// Emit a raw Ethernet frame through the active NIC's TX path.  The descriptor
// ring is set up lazily from a static buffer in the kernel heap image.
alignas(16) static u8 g_txFrame[2048];

static bool net_send_frame(const u8* frame, usize len)
{
    if (!g_useVirtio && !g_mmio && !g_rtl) return false;
    if (len > sizeof(g_txFrame)) return false;
    memcpy(g_txFrame, frame, len);
    if (g_useVirtio)
        return VirtioNetSend(g_txFrame, len);
    if (g_isE1000 && g_mmio) {
        // Simple e1000 TX: single descriptor at a fixed physical address.  The
        // descriptor lives in the identity-mapped low 4 GiB region.
        // TDLEN is granulated to 128 bytes; writing 16 is rounded down to 0
        // and the controller silently refuses to transmit anything.
        alignas(16) static u8 desc[128];
        u64 phys = (u64)(usize)g_txFrame;
        u64 dphys = (u64)(usize)desc;
        // Zero descriptor and write buffer address / length / status.
        memset(desc, 0, sizeof(desc));
        u32* d = (u32*)desc;
        d[0] = (u32)phys;
        d[1] = (u32)(phys >> 32);
        d[2] = (u32)len;
        // e1000e (82574L) requires EOP|IFCS in the descriptor command field;
        // without EOP the MAC never considers the packet complete and drops it.
        d[3] = (1u << 0) | (1u << 1) | (1u << 3);   // EOP | IFCS | RS
        // The e1000e model latches the TX ring configuration when EN is
        // asserted, so disable first, program the ring, then re-enable.
        g_mmio[E1000_TCTL] &= ~(1u << 1);
        g_mmio[E1000_TDBAL] = (u32)dphys;
        g_mmio[E1000_TDBAH] = (u32)(dphys >> 32);
        g_mmio[E1000_TDLEN] = 128;
        g_mmio[E1000_TDH] = 0;
        g_mmio[E1000_TDT] = 1;
        g_mmio[E1000_TCTL] = (1u << 1) | (1u << 3) | (0x10u << 12);
        return true;
    }
    return false;                       // RTL8139 TX is not wired up yet
}

bool NetArpRequest(const u8* targetIp)
{
    if (!targetIp || g_count < 1) return false;
    const NetDevice& d = g_devs[0];
    static u8 frame[64];
    memset(frame, 0, sizeof(frame));
    for (int i = 0; i < 6; ++i) frame[i] = 0xFF;             // broadcast
    memcpy(frame + 6, d.mac, 6);
    frame[12] = 0x08; frame[13] = 0x06;                     // ARP
    frame[14] = 0; frame[15] = 1;                           // Ethernet
    frame[16] = 0x08; frame[17] = 0;                        // IPv4
    frame[18] = 6; frame[19] = 4;                           // hw/proto len
    frame[20] = 0; frame[21] = 1;                           // request
    memcpy(frame + 22, d.mac, 6);
    memcpy(frame + 28, d.ip, 4);
    memcpy(frame + 38, targetIp, 4);
    return net_send_frame(frame, 42);
}

bool NetUdpSend(const u8* targetIp, u16 srcPort, u16 dstPort,
                const u8* data, usize len)
{
    if (!targetIp || !data || g_count < 1 || len > 1200) return false;
    const NetDevice& d = g_devs[0];
    static u8 frame[1400];
    memset(frame, 0, sizeof(frame));
    for (int i = 0; i < 6; ++i) frame[i] = 0xFF;
    memcpy(frame + 6, d.mac, 6);
    frame[12] = 0x08; frame[13] = 0x00;                     // IPv4
    frame[14] = 0x45; frame[15] = 0;
    u16 total = (u16)(20 + 8 + len);
    frame[16] = (u8)(total >> 8); frame[17] = (u8)total;
    frame[18] = 0; frame[19] = 0;                           // identification
    frame[20] = 0x40; frame[21] = 0;                        // DF, no fragment
    frame[22] = 64; frame[23] = 17;                         // TTL, UDP
    u16 ipCs = NetChecksum(frame + 14, 20);
    frame[24] = (u8)(ipCs >> 8); frame[25] = (u8)ipCs;
    memcpy(frame + 26, d.ip, 4);
    memcpy(frame + 30, targetIp, 4);
    u16 sp = be16(srcPort), dp = be16(dstPort), ul = be16((u16)(8 + len));
    frame[34] = (u8)(sp >> 8); frame[35] = (u8)sp;
    frame[36] = (u8)(dp >> 8); frame[37] = (u8)dp;
    frame[38] = (u8)(ul >> 8); frame[39] = (u8)ul;
    frame[40] = 0; frame[41] = 0;                           // UDP checksum off
    memcpy(frame + 42, data, len);
    return net_send_frame(frame, 14 + total);
}

// ---------------------------------------------------------------------------
// Receive path, ARP resolution and DNS (IPv4 UDP)
// ---------------------------------------------------------------------------
static u32 g_rxFrames = 0;
static bool net_recv_frame(u8* out, usize* outLen)
{
    if (g_useVirtio) return VirtioNetRecv(out, outLen);
    if (!g_mmio || !g_isE1000) return false;
    volatile u32* regs = g_mmio;
    u32 head = regs[E1000_RDH] & (RX_DESC_COUNT - 1);
    for (u32 k = 0; k < RX_DESC_COUNT; ++k) {
        u32 i = (head + k) & (RX_DESC_COUNT - 1);
        volatile u32* d = (volatile u32*)(g_rxDesc + i * 16);
        if (!(d[3] & 1)) continue;
        u32 len = d[2] & 0xFFFF;
        if (len > sizeof(g_rxBuf[0])) len = sizeof(g_rxBuf[0]);
        if (len > *outLen) len = (u32)*outLen;
        memcpy(out, g_rxBuf[i], len);
        *outLen = len;
        ++g_rxFrames;
        d[3] = 0;
        regs[E1000_RDT] = i;
        return true;
    }
    return false;
}

static bool net_wait_frame(u8* frame, usize* len, u32 tries)
{
    for (u32 i = 0; i < tries; ++i) {
        if (net_recv_frame(frame, len)) return true;
        for (u32 k = 0; k < 100; ++k) io_wait();
    }
    return false;
}

static bool arp_resolve(const u8* ip, u8 mac[6])
{
    if (!NetArpRequest(ip)) return false;
    u8 frame[2048];
    for (u32 attempt = 0; attempt < 6; ++attempt) {
        if (attempt) NetArpRequest(ip);
        for (u32 i = 0; i < 400; ++i) {
            usize len = sizeof(frame);
            if (!net_wait_frame(frame, &len, 1)) continue;
            if (len < 42 || frame[12] != 0x08 || frame[13] != 0x06) continue;
            // ARP operation is 2 for a reply, 1 for a request.  Checking for
            // 1 here used to discard every reply and made DNS look like a
            // hardware failure.
            if (frame[20] || frame[21] != 2) continue;   // ARP reply
            if (memcmp(frame + 28, ip, 4) != 0) continue;
            memcpy(mac, frame + 22, 6);
            return true;
        }
    }
    return false;
}

static bool net_send_udp_to(const u8* dstMac, const u8* srcIp, const u8* dstIp,
                            u16 srcPort, u16 dstPort, const u8* payload, usize len)
{
    const NetDevice& d = g_devs[0];
    static u8 frame[1400];
    memset(frame, 0, sizeof(frame));
    memcpy(frame, dstMac, 6);
    memcpy(frame + 6, d.mac, 6);
    frame[12] = 0x08; frame[13] = 0x00;
    frame[14] = 0x45;
    u16 total = (u16)(28 + len);
    frame[16] = (u8)(total >> 8); frame[17] = (u8)total;
    frame[20] = 0x40; frame[22] = 64; frame[23] = 17;
    u16 ipCs = NetChecksum(frame + 14, 20);
    frame[24] = (u8)(ipCs >> 8); frame[25] = (u8)ipCs;
    memcpy(frame + 26, srcIp, 4);
    memcpy(frame + 30, dstIp, 4);
    u16 sp = be16(srcPort), dp = be16(dstPort), ul = be16((u16)(8 + len));
    frame[34] = (u8)(sp >> 8); frame[35] = (u8)sp;
    frame[36] = (u8)(dp >> 8); frame[37] = (u8)dp;
    frame[38] = (u8)(ul >> 8); frame[39] = (u8)ul;
    memcpy(frame + 42, payload, len);
    return net_send_frame(frame, 14 + total);
}

// ---------------------------------------------------------------------------
// TCP: one connection, real segments, real checksums.
// ---------------------------------------------------------------------------
static u16 tcp_checksum(const u8* src, const u8* dst, const u8* seg, usize len)
{
    static u8 buf[1632];
    memset(buf, 0, 12);
    memcpy(buf, src, 4);
    memcpy(buf + 4, dst, 4);
    buf[9] = 6;                                     // TCP protocol number
    buf[10] = (u8)(len >> 8);
    buf[11] = (u8)len;
    memcpy(buf + 12, seg, len);
    return NetChecksum(buf, 12 + len);
}

static bool tcp_emit(TcpConn* c, u8 flags, u32 seq, u32 ack,
                     const u8* payload, usize len)
{
    if (!c || g_count < 1 || len > 1200) return false;
    const NetDevice& d = g_devs[0];
    static u8 frame[1600];
    memset(frame, 0, sizeof(frame));
    memcpy(frame, c->rmac, 6);
    memcpy(frame + 6, d.mac, 6);
    frame[12] = 0x08; frame[13] = 0x00; frame[14] = 0x45;
    u16 total = (u16)(40 + len);
    frame[16] = (u8)(total >> 8); frame[17] = (u8)total;
    frame[20] = 0x40; frame[22] = 64; frame[23] = 6;
    u16 ipcs = NetChecksum(frame + 14, 20);
    frame[24] = (u8)(ipcs >> 8); frame[25] = (u8)ipcs;
    memcpy(frame + 26, d.ip, 4);
    memcpy(frame + 30, c->rip, 4);

    u8* tcp = frame + 34;
    u16 sp = be16(c->lport), dp = be16(c->rport);
    tcp[0] = (u8)(sp >> 8); tcp[1] = (u8)sp;
    tcp[2] = (u8)(dp >> 8); tcp[3] = (u8)dp;
    tcp[4] = (u8)(seq >> 24); tcp[5] = (u8)(seq >> 16);
    tcp[6] = (u8)(seq >> 8);  tcp[7] = (u8)seq;
    tcp[8] = (u8)(ack >> 24); tcp[9] = (u8)(ack >> 16);
    tcp[10] = (u8)(ack >> 8); tcp[11] = (u8)ack;
    tcp[12] = 0x50; tcp[13] = flags; tcp[14] = 0x20;
    if (len) memcpy(tcp + 20, payload, len);
    u16 cs = tcp_checksum(d.ip, c->rip, tcp, 20 + len);
    tcp[16] = (u8)(cs >> 8); tcp[17] = (u8)cs;
    return net_send_frame(frame, 14 + total);
}

static u32 tcp_seq(const u8* tcp, int field)
{
    const u8* p = tcp + (field == 0 ? 4 : 8);
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

// Poll for a segment belonging to this connection.  Frames with a bad TCP
// checksum or a different 4-tuple are discarded instead of confusing the FSM.
static bool tcp_poll(TcpConn* c, u8* frame, usize* cap, u32 ticks)
{
    if (!c || g_count < 1) return false;
    u64 deadline = TimerTicks() + (ticks ? ticks : 1);
    do {
        usize len = *cap;
        if (net_recv_frame(frame, &len)) {
            *cap = len;
            if (len < 54 || frame[12] != 0x08 || frame[13] != 0x00 ||
                frame[23] != 6 || memcmp(frame + 26, c->rip, 4) != 0)
                continue;
            const u8* tcp = frame + 34;
            u16 sp = (u16)((tcp[0] << 8) | tcp[1]);
            u16 dp = (u16)((tcp[2] << 8) | tcp[3]);
            if (sp != c->rport || dp != c->lport) {
                continue;
            }
            u32 off = (u32)(tcp[12] >> 4) * 4;
            if (34 + off > len) continue;
            usize segLen = len - 34 - off;
            u16 cs = tcp_checksum(c->rip, g_devs[0].ip, tcp, off + segLen);
            if (cs != 0 && cs != 0xFFFF) {
                continue;
            }
            return true;
        }
        for (int k = 0; k < 32; ++k) io_wait();
    } while (TimerTicks() < deadline);
    return false;
}

static void tcp_stash(TcpConn* c, const u8* data, usize len)
{
    if (!c || !data || !len) return;
    usize free = sizeof(c->pending) - c->pendingLen;
    if (free > len) free = len;
    memcpy(c->pending + c->pendingLen, data, free);
    c->pendingLen = (u16)(c->pendingLen + free);
}

bool NetTcpConnect(const u8* ip, u16 port, TcpConn* c)
{
    if (!c || !ip || !port || g_count < 1) return false;
    memset(c, 0, sizeof(*c));
    memcpy(c->rip, ip, 4);
    c->lport = (u16)(0x4E51 + (u16)(TimerTicks() & 0x1FF));
    c->rport = port;
    c->sndNxt = 0x12345678u ^ (u32)(TimerTicks() << 8);
    if (!arp_resolve(ip, c->rmac)) {
        serial_printf("TCP: ARP failed for %u.%u.%u.%u\n", ip[0], ip[1], ip[2], ip[3]);
        return false;
    }

    // SYN -> SYN+ACK -> ACK
    if (!tcp_emit(c, 0x02, c->sndNxt, 0, nullptr, 0)) return false;
    c->state = TCP_SYN_SENT;
    u8 frame[2048];
    for (u32 attempt = 0; attempt < 4 && c->state != TCP_ESTABLISHED; ++attempt) {
        for (u32 i = 0; i < 120; ++i) {
            usize cap = sizeof(frame);
            if (!tcp_poll(c, frame, &cap, 1)) continue;
            const u8* tcp = frame + 34;
            if ((tcp[13] & 0x12) != 0x12) continue;      // SYN+ACK
            c->rcvNxt = tcp_seq(tcp, 1) + 1;
            c->sndNxt += 1;
            tcp_emit(c, 0x10, c->sndNxt, c->rcvNxt, nullptr, 0);
            c->sndUna = c->sndNxt;
            c->state = TCP_ESTABLISHED;
            return true;
        }
        if (c->state != TCP_ESTABLISHED)                  // retransmit SYN
            tcp_emit(c, 0x02, c->sndNxt, 0, nullptr, 0);
    }
    return false;
}

usize NetTcpSend(TcpConn* c, const u8* data, usize len)
{
    if (!c || c->state != TCP_ESTABLISHED || !data || !len) return 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        tcp_emit(c, 0x18, c->sndNxt, c->rcvNxt, data, len);
        u8 frame[2048];
        for (u32 i = 0; i < 100; ++i) {
            usize cap = sizeof(frame);
            if (!tcp_poll(c, frame, &cap, 1)) continue;
            const u8* tcp = frame + 34;
            u32 off = (u32)(tcp[12] >> 4) * 4;
            if (34 + off > cap) continue;
            usize plen = cap - 34 - off;
            if (plen) tcp_stash(c, tcp + off, plen);     // piggy-backed data
            if (tcp[13] & 0x01) c->rcvNxt = tcp_seq(tcp, 1) + 1;
            if (!(tcp[13] & 0x10)) continue;
            u32 ack = tcp_seq(tcp, 1);
            if ((i32)(ack - c->sndNxt) <= 0) continue;
            c->sndUna = ack;
            c->sndNxt = ack;
            return len;
        }
    }
    return 0;                                           // retransmit budget spent
}

usize NetTcpRecv(TcpConn* c, u8* out, usize cap, u32 ticks)
{
    if (!c || !out || !cap) return 0;
    usize used = 0;
    if (c->pendingLen) {
        usize n = c->pendingLen < cap ? c->pendingLen : cap;
        memcpy(out, c->pending, n);
        c->pendingLen = (u16)(c->pendingLen - n);
        if (c->pendingLen)
            memmove(c->pending, c->pending + n, c->pendingLen);
        return n;
    }
    u64 deadline = TimerTicks() + (ticks ? ticks : 1);
    while (used < cap && TimerTicks() < deadline) {
        u8 frame[2048];
        usize len = sizeof(frame);
        if (!tcp_poll(c, frame, &len, 1)) continue;
        const u8* tcp = frame + 34;
        u32 off = (u32)(tcp[12] >> 4) * 4;
        if (34 + off > len) continue;
        usize plen = len - 34 - off;
        if (plen) {
            usize n = plen < cap - used ? plen : cap - used;
            memcpy(out + used, tcp + off, n);
            used += n;
            c->rcvNxt = tcp_seq(tcp, 0) + (u32)plen;
            tcp_emit(c, 0x10, c->sndNxt, c->rcvNxt, nullptr, 0);
        }
        if (tcp[13] & 0x01) {                           // FIN from peer
            c->rcvNxt = tcp_seq(tcp, 0) + (u32)plen + 1;
            tcp_emit(c, 0x11, c->sndNxt, c->rcvNxt, nullptr, 0);
            c->state = TCP_CLOSING;
            break;
        }
    }
    out[used] = 0;
    return used;
}

void NetTcpClose(TcpConn* c)
{
    if (!c || c->state == TCP_CLOSED) return;
    tcp_emit(c, 0x11, c->sndNxt, c->rcvNxt, nullptr, 0);
    u8 frame[2048];
    for (u32 i = 0; i < 80; ++i) {
        usize cap = sizeof(frame);
        if (!tcp_poll(c, frame, &cap, 1)) continue;
        const u8* tcp = frame + 34;
        if ((tcp[13] & 0x01) == 0) continue;
        c->rcvNxt = tcp_seq(tcp, 0) + 1;
        tcp_emit(c, 0x10, c->sndNxt, c->rcvNxt, nullptr, 0);
        break;
    }
    c->state = TCP_CLOSED;
}

const char* NetTcpState(const TcpConn* c)
{
    if (!c) return "none";
    switch (c->state) {
    case TCP_SYN_SENT:    return "syn-sent";
    case TCP_ESTABLISHED: return "established";
    case TCP_CLOSING:     return "closing";
    default:              return "closed";
    }
}

bool NetHttpGet(const char* host, const char* path, char* out, usize cap)
{
    if (!host || !*host || !out || !cap || g_count < 1) return false;
    out[0] = 0;
    u8 ip[4];
    if (!NetDnsResolve(host, ip)) {
        serial_printf("Net: HTTP DNS failed for %s\n", host);
        return false;
    }
    TcpConn conn;
    if (!NetTcpConnect(ip, 80, &conn)) return false;

    char request[512];
    usize rn = 0;
    auto append = [&](const char* str) {
        while (*str && rn + 1 < sizeof(request)) request[rn++] = *str++;
    };
    append("GET ");
    append(path && *path ? path : "/");
    append(" HTTP/1.1\r\nHost: ");
    append(host);
    append("\r\nConnection: close\r\n\r\n");
    if (!NetTcpSend(&conn, (const u8*)request, rn)) {
        serial_printf("TCP: request send failed\n");
        NetTcpClose(&conn);
        return false;
    }

    usize used = 0;
    for (u32 i = 0; i < 80 && used + 1 < cap; ++i) {
        usize n = NetTcpRecv(&conn, (u8*)out + used, cap - used - 1, 4);
        used += n;
        out[used] = 0;
        if (conn.state != TCP_ESTABLISHED) break;
        if (!n && used) break;
    }
    NetTcpClose(&conn);
    return used > 0;
}

bool NetDnsResolve(const char* host, u8 ip[4])
{
    if (!host || !*host || !ip || g_count < 1) return false;
    const NetDevice& d = g_devs[0];
    u8 dnsIp[4] = { 10, 0, 2, 3 };
    u8 gwMac[6];
    if (!arp_resolve(dnsIp, gwMac)) {
        serial_printf("Net: DNS gateway ARP failed\n");
        return false;
    }
    u8 query[512];
    usize q = 0;
    u16 txid = be16(0x4E4F);
    query[q++] = (u8)(txid >> 8); query[q++] = (u8)txid;
    query[q++] = 0x01; query[q++] = 0x00;
    query[q++] = 0; query[q++] = 1;
    query[q++] = 0; query[q++] = 0;
    query[q++] = 0; query[q++] = 0;
    query[q++] = 0; query[q++] = 0;
    const char* label = host;
    while (*label) {
        const char* dot = net_strchr(label, '.');
        usize n = dot ? (usize)(dot - label) : strlen(label);
        if (!n || n > 63 || q + n + 1 > sizeof(query)) return false;
        query[q++] = (u8)n;
        memcpy(query + q, label, n);
        q += n;
        if (!dot) break;
        label = dot + 1;
    }
    query[q++] = 0;
    query[q++] = 0; query[q++] = 1;
    query[q++] = 0; query[q++] = 1;
    if (!net_send_udp_to(gwMac, d.ip, dnsIp, 0x4E4F, 53, query, q))
        return false;

    u8 frame[2048];
    for (u32 i = 0; i < 1200; ++i) {
        usize len = sizeof(frame);
        if (!net_wait_frame(frame, &len, 1)) continue;
        if (len < 42 || frame[12] != 0x08 || frame[13] != 0x00) continue;
        if (frame[23] != 17) continue;                  // UDP
        if (memcmp(frame + 26, dnsIp, 4) != 0) continue;
        // The UDP header sits after the variable-length IPv4 header, not after
        // the whole IP total length (which also counts the UDP payload).
        usize ihl = (usize)(frame[14] & 0x0F) * 4;
        usize udp = 14 + ihl;
        if (len < udp + 8) continue;
        usize dlen = len - udp - 8;
        const u8* p = frame + udp + 8;
        if (dlen < 12 || p[0] != 0x4E || p[1] != 0x4F) continue;
        if (!(p[2] & 0x80) || (p[3] & 0x0F) != 0) continue;
        u16 questions = (u16)((p[4] << 8) | p[5]);
        u16 answers = (u16)((p[6] << 8) | p[7]);
        if (!answers) continue;

        // DNS names are label chains terminated by zero, except for 0xC0xx
        // compression pointers, which take exactly two bytes.
        usize off = 12;
        for (u16 q = 0; q < questions; ++q) {
            while (off < dlen) {
                u8 l = p[off];
                if (l & 0xC0) { off += 2; break; }
                ++off;
                if (!l) break;
                off += l;
            }
            if (off + 4 > dlen) break;
            off += 4;                                   // QTYPE + QCLASS
        }
        for (u16 a = 0; a < answers; ++a) {
            while (off < dlen) {
                u8 l = p[off];
                if (l & 0xC0) { off += 2; break; }
                ++off;
                if (!l) break;
                off += l;
            }
            if (off + 10 > dlen) break;
            u16 type = (u16)((p[off] << 8) | p[off + 1]);
            u16 cls = (u16)((p[off + 2] << 8) | p[off + 3]);
            u16 rdlen = (u16)((p[off + 8] << 8) | p[off + 9]);
            off += 10;
            if (type == 1 && cls == 1 && rdlen == 4 && off + 4 <= dlen) {
                memcpy(ip, p + off, 4);
                return true;
            }
            off += rdlen;
        }
    }
    return false;
}
