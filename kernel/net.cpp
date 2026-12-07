#include "net.h"
#include "paging.h"
#include "format.h"
#include "serial.h"
#include "types.h"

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

static void e1000_read_mac(volatile u32* regs, u8* mac)
{
    u32 lo = regs[E1000_RAL];
    u32 hi = regs[E1000_RAH];
    for (int i = 0; i < 4; ++i) mac[i] = (u8)(lo >> (i * 8));
    mac[4] = (u8)hi;
    mac[5] = (u8)(hi >> 8);
}

static bool e1000_init(volatile u32* regs, u8* mac)
{
    regs[E1000_CTRL] |= (1u << 4) | (1u << 5);   // ASDE, SLU
    for (int i = 0; i < 1000; ++i) io_wait();
    regs[E1000_CTRL] |= (1u << 1);                // RST
    for (int i = 0; i < 1000; ++i) io_wait();
    regs[E1000_CTRL] = 0;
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
    regs[E1000_RCTL] = (1u << 1) | (1u << 15);   // EN | BAM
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
    out[o] = 0;
}

// ---------------------------------------------------------------------------
// Protocol helpers
// ---------------------------------------------------------------------------
static u16 be16(u16 v) { return (u16)((v >> 8) | (v << 8)); }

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
static u8 g_txFrame[2048];

static bool net_send_frame(const u8* frame, usize len)
{
    if (!g_mmio && !g_rtl) return false;
    if (len > sizeof(g_txFrame)) return false;
    memcpy(g_txFrame, frame, len);
    if (g_isE1000 && g_mmio) {
        // Simple e1000 TX: single descriptor at a fixed physical address.  The
        // descriptor lives in the identity-mapped low 4 GiB region.
        static u8 desc[16];
        u64 phys = (u64)(usize)g_txFrame;
        u64 dphys = (u64)(usize)desc;
        // Zero descriptor and write buffer address / length / status.
        memset(desc, 0, sizeof(desc));
        u32* d = (u32*)desc;
        d[0] = (u32)phys;
        d[1] = (u32)(phys >> 32);
        d[2] = (u32)len;
        d[3] = 0;
        g_mmio[E1000_TDBAL] = (u32)dphys;
        g_mmio[E1000_TDBAH] = (u32)(dphys >> 32);
        g_mmio[E1000_TDLEN] = 16;
        g_mmio[E1000_TDH] = 0;
        g_mmio[E1000_TDT] = 1;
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
static bool net_recv_frame(u8* out, usize* outLen)
{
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
            if (frame[20] || frame[21] != 1) continue;   // ARP reply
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

static bool net_send_tcp(const u8* dstMac, const u8* dstIp, u8 flags,
                         u32 seq, u32 ack, const u8* payload, usize len)
{
    const NetDevice& d = g_devs[0];
    static u8 frame[1600];
    memset(frame, 0, sizeof(frame));
    memcpy(frame, dstMac, 6);
    memcpy(frame + 6, d.mac, 6);
    frame[12] = 0x08; frame[13] = 0x00;
    frame[14] = 0x45;
    u16 total = (u16)(40 + len);
    frame[16] = (u8)(total >> 8); frame[17] = (u8)total;
    frame[20] = 0x40; frame[22] = 64; frame[23] = 6;
    u16 ipCs = NetChecksum(frame + 14, 20);
    frame[24] = (u8)(ipCs >> 8); frame[25] = (u8)ipCs;
    memcpy(frame + 26, d.ip, 4);
    memcpy(frame + 30, dstIp, 4);
    u8* tcp = frame + 34;
    u16 sp = be16(0x4E50), dp = be16(80);
    tcp[0] = (u8)(sp >> 8); tcp[1] = (u8)sp;
    tcp[2] = (u8)(dp >> 8); tcp[3] = (u8)dp;
    tcp[4] = (u8)(seq >> 24); tcp[5] = (u8)(seq >> 16);
    tcp[6] = (u8)(seq >> 8);  tcp[7] = (u8)seq;
    tcp[8] = (u8)(ack >> 24); tcp[9] = (u8)(ack >> 16);
    tcp[10] = (u8)(ack >> 8); tcp[11] = (u8)ack;
    tcp[12] = 0x50; tcp[13] = flags;
    tcp[14] = 0x20; tcp[15] = 0x00;
    if (len) memcpy(tcp + 20, payload, len);

    // TCP checksum over pseudo-header + segment.
    static u8 csum[1600];
    memset(csum, 0, 12);
    memcpy(csum, d.ip, 4);
    memcpy(csum + 4, dstIp, 4);
    csum[9] = 6;
    csum[11] = (u8)(20 + len);
    memcpy(csum + 12, tcp, 20 + len);
    u16 tc = NetChecksum(csum, 12 + 20 + len);
    tcp[16] = (u8)(tc >> 8); tcp[17] = (u8)tc;
    return net_send_frame(frame, 14 + total);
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
    const NetDevice& d = g_devs[0];
    u8 gwIp[4] = { 10, 0, 2, 2 };
    u8 gwMac[6];
    if (!arp_resolve(gwIp, gwMac)) return false;

    u32 seq = 0x12345678u;
    if (!net_send_tcp(gwMac, ip, 0x02, seq, 0, nullptr, 0)) return false;
    u8 frame[2048];
    u32 peerSeq = 0;
    bool handshaken = false;
    for (u32 i = 0; i < 3000 && !handshaken; ++i) {
        usize len = sizeof(frame);
        if (!net_wait_frame(frame, &len, 1)) continue;
        if (len < 54 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 6) continue;
        if (memcmp(frame + 26, ip, 4) != 0) continue;
        const u8* tcp = frame + 34;
        if ((tcp[13] & 0x12) != 0x12) continue;    // SYN+ACK
        peerSeq = ((u32)tcp[4] << 24) | ((u32)tcp[5] << 16) |
                  ((u32)tcp[6] << 8) | tcp[7];
        handshaken = true;
    }
    if (!handshaken) return false;

    char request[512];
    usize rn = 0;
    auto append = [&](const char* s) {
        while (*s && rn + 1 < sizeof(request)) request[rn++] = *s++;
    };
    append("GET ");
    append(path && *path ? path : "/");
    append(" HTTP/1.0\r\nHost: ");
    append(host);
    append("\r\nConnection: close\r\n\r\n");
    seq += 1;
    u32 ack = peerSeq + 1;
    net_send_tcp(gwMac, ip, 0x18, seq, ack, (const u8*)request, rn);

    usize used = 0;
    for (u32 i = 0; i < 6000 && used + 1 < cap; ++i) {
        usize len = sizeof(frame);
        if (!net_wait_frame(frame, &len, 1)) continue;
        if (len < 54 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 6) continue;
        if (memcmp(frame + 26, ip, 4) != 0) continue;
        const u8* tcp = frame + 34;
        u16 sport = (u16)((tcp[0] << 8) | tcp[1]);
        if (sport != 80) continue;
        u32 off = (u32)(tcp[12] >> 4) * 4;
        if (34 + off > len) continue;
        usize payload = len - 34 - off;
        if (!payload) continue;
        if (used + payload + 1 > cap) payload = cap - used - 1;
        memcpy(out + used, tcp + off, payload);
        used += payload;
        out[used] = 0;
        if (tcp[13] & 0x01) break;                 // FIN
    }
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
        if (frame[23] != 17) continue;
        if (memcmp(frame + 26, dnsIp, 4) != 0) continue;
        usize udp = 14 + ((frame[16] << 8) | frame[17]);
        if (len < udp + 8 || udp + 8 > len) continue;
        const u8* p = frame + udp + 8;
        if (p[0] != 0x4E || p[1] != 0x4F) continue;
        if (!(p[2] & 0x80) || (p[3] & 0x0F) != 0) continue;
        u16 answers = (u16)((p[6] << 8) | p[7]);
        if (!answers) continue;
        usize off = 12;
        for (u16 a = 0; a < answers; ++a) {
            while (off < len && p[off]) off += p[off] + 1;
            off += 5;
            if (off + 12 > len || p[off] != 0 || p[off + 1] != 1) break;
            if ((p[off + 8] << 8 | p[off + 9]) != 4) break;
            memcpy(ip, p + off + 10, 4);
            return true;
        }
    }
    return false;
}
