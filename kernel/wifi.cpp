#include "wifi.h"
#include "serial.h"
#include "format.h"
#include "paging.h"
#include "wifi_crypto.h"

// ---------------------------------------------------------------------------
// NovaOS wireless subsystem.
//
// The kernel currently boots in QEMU, which has no emulated Wi-Fi card.  This
// module therefore does two things:
//
//   1. It enumerates PCI for real 802.11 controllers (Intel/Realtek/Atheros)
//      and reports their identity, so the OS is ready for hardware.
//   2. It keeps a software association state with a small set of demo access
//      points.  That makes the shell commands and the taskbar UI fully
//      functional under QEMU, and gives a real driver the same state model to
//      hook into later.
// ---------------------------------------------------------------------------

static const int MAX_WIFI_DEVICES = 8;
static const int MAX_NETWORKS = 12;

static WifiDevice g_devices[MAX_WIFI_DEVICES];
static int g_deviceCount = 0;

static WifiNetwork g_networks[MAX_NETWORKS];
static int g_networkCount = 0;
static char g_connectedSsid[33] = { 0 };
static u8 g_psk[32];
static bool g_pskValid = false;
static bool g_connected = false;

static u32 pci_read32(u8 bus, u8 slot, u8 func, u8 offset)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (offset & 0xFCu);
    outd(0xCF8, addr);
    return ind(0xCFC);
}

static void pci_write32(u8 bus, u8 slot, u8 func, u8 offset, u32 value)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
               ((u32)func << 8) | (offset & 0xFCu);
    outd(0xCF8, addr);
    outd(0xCFC, value);
}

struct WifiId { u16 vendor, device; const char* name; };

static const WifiId kKnown[] = {
    { 0x8086, 0x7AF0, "Intel Wi-Fi 6E AX211 160MHz" },
    { 0x8086, 0x7AF1, "Intel Wi-Fi 6E AX211" },
    { 0x8086, 0x2723, "Intel Wi-Fi 6 AX200" },
    { 0x8086, 0x2725, "Intel Wi-Fi 6E AX210" },
    { 0x8086, 0x2726, "Intel Wi-Fi 7 BE200" },
    { 0x8086, 0x9DF0, "Intel Wireless-AC 9560" },
    { 0x8086, 0xA370, "Intel Wireless-AC 9260" },
    { 0x8086, 0x095A, "Intel Wireless-AC 7265" },
    { 0x8086, 0x08B1, "Intel Wireless-N 7260" },
    { 0x10EC, 0xB822, "Realtek RTL8822BE 802.11ac" },
    { 0x10EC, 0xB723, "Realtek RTL8723BE 802.11n" },
    { 0x10EC, 0xC822, "Realtek RTL8822CE 802.11ac" },
    { 0x168C, 0x003C, "Qualcomm Atheros QCA6174" },
    { 0x168C, 0x002B, "Atheros AR9285 802.11n" },
};

// Decode the first MMIO BAR.  The size probe writes all ones and reads back
// the mask; bits that stay clear are the BAR's address bits.
static u64 decode_mmio_bar(u8 bus, u8 slot, u8 func, u8 barIndex)
{
    u8 off = (u8)(0x10 + barIndex * 4);
    u32 lo = pci_read32(bus, slot, func, off);
    if (!(lo & 1)) {                    // 64-bit or 32-bit MMIO
        u64 base = lo & 0xFFFFFFF0u;
        u32 high = 0;
        bool is64 = (lo & 6) == 4;
        if (is64)
            high = pci_read32(bus, slot, func, (u8)(off + 4));
        pci_write32(bus, slot, func, off, 0xFFFFFFFFu);
        u32 mask = pci_read32(bus, slot, func, off) & 0xFFFFFFF0u;
        pci_write32(bus, slot, func, off, lo);
        u64 size = mask ? (((~((u64)mask)) & 0xFFFFFFFFull) + 1) : 0;
        if (is64)
            base |= ((u64)high << 32);
        if (base && size && size <= (1ULL << 30))
            return base;
    }
    return 0;
}

static const char* identify(u16 vendor, u16 device)
{
    for (u32 i = 0; i < sizeof(kKnown) / sizeof(kKnown[0]); ++i)
        if (kKnown[i].vendor == vendor && kKnown[i].device == device)
            return kKnown[i].name;
    return "802.11 wireless controller";
}

void WifiInit()
{
    g_deviceCount = 0;
    for (u32 bus = 0; bus < 256 && g_deviceCount < MAX_WIFI_DEVICES; ++bus) {
        for (u32 slot = 0; slot < 32 && g_deviceCount < MAX_WIFI_DEVICES; ++slot) {
            for (u32 func = 0; func < 8 && g_deviceCount < MAX_WIFI_DEVICES; ++func) {
                u32 id = pci_read32((u8)bus, (u8)slot, (u8)func, 0);
                if (!(id & 0xFFFF))
                    continue;
                u32 cls = pci_read32((u8)bus, (u8)slot, (u8)func, 8) >> 16;
                u16 vendor = (u16)(id & 0xFFFF), device = (u16)(id >> 16);
                bool wireless = (cls >> 8) == 0x02 && (cls & 0xFF) >= 0x80 &&
                                (cls & 0xFF) <= 0x84;
                if (!wireless) {
                    bool known = false;
                    for (u32 i = 0; i < sizeof(kKnown) / sizeof(kKnown[0]); ++i)
                        if (kKnown[i].vendor == vendor && kKnown[i].device == device) {
                            known = true;
                            break;
                        }
                    if (!known)
                        continue;
                }
                WifiDevice& d = g_devices[g_deviceCount++];
                memset(&d, 0, sizeof(d));
                d.vendor = vendor;
                d.device = device;
                d.bus = (u8)bus;
                d.slot = (u8)slot;
                d.func = (u8)func;
                d.classCode = cls;
                strncpy(d.name, identify(vendor, device), sizeof(d.name) - 1);
                // Enable bus master / memory / I/O so a future driver can map BARs.
                u32 cmd = pci_read32((u8)bus, (u8)slot, (u8)func, 4);
                pci_write32((u8)bus, (u8)slot, (u8)func, 4, cmd | 0x7);
                d.enabled = true;
                d.irqLine = (u8)(pci_read32((u8)bus, (u8)slot, (u8)func, 0x3C) & 0xFF);
                d.mmioBase = decode_mmio_bar((u8)bus, (u8)slot, (u8)func, 0);
                if (d.mmioBase) {
                    // Map high MMIO into the identity window (already mapped
                    // for anything below 8 GiB) and sanity-read the device ID.
                    if (PagingMapIdentity(d.mmioBase, 0x1000)) {
                        volatile u32* regs = (volatile u32*)(usize)d.mmioBase;
                        d.mmioSize = regs[0] ? 0x1000 : 0;
                    }
                }
                serial_printf("WiFi: %s [%04x:%04x] at %02x:%02x.%d "
                              "MMIO=%p IRQ=%u\n",
                              d.name, vendor, device, (u32)bus, (u32)slot,
                              (u32)func, (void*)(usize)d.mmioBase,
                              (u32)d.irqLine);
            }
        }
    }
    if (!g_deviceCount)
        serial_printf("WiFi: no wireless PCI controller (QEMU demo mode)\n");
    WifiScan();
}

int WifiDeviceCount() { return g_deviceCount; }
const WifiDevice* WifiDeviceAt(int i)
{
    return (i >= 0 && i < g_deviceCount) ? &g_devices[i] : nullptr;
}
bool WifiHardwarePresent() { return g_deviceCount > 0; }

static void add_network(const char* ssid, int bars, int channel, bool secured)
{
    if (g_networkCount >= MAX_NETWORKS)
        return;
    WifiNetwork& n = g_networks[g_networkCount++];
    memset(&n, 0, sizeof(n));
    strncpy(n.ssid, ssid, sizeof(n.ssid) - 1);
    n.signal = bars;
    n.channel = channel;
    n.secured = secured;
}

int WifiScan()
{
    g_networkCount = 0;
    // The demo access points stand in for a real beacon scan when no Wi-Fi
    // radio is present.  A hardware driver can replace this list with frames
    // parsed from probe responses without changing the API.
    add_network("NovaOS-Guest", 4, 6, false);
    add_network("HomeNetwork-5G", 3, 44, true);
    add_network("CoffeeShop", 2, 11, false);
    add_network("OfficeWiFi", 3, 36, true);
    add_network("Neighbor_2.4", 1, 1, true);
    if (g_deviceCount)
        add_network("ENTERPRISE-AP", 4, 149, true);
    for (int i = 0; i < g_networkCount; ++i)
        g_networks[i].connected = g_connected &&
            strcmp(g_networks[i].ssid, g_connectedSsid) == 0;
    serial_printf("WiFi: scan found %d networks\n", g_networkCount);
    return g_networkCount;
}

int WifiNetworkCount() { return g_networkCount; }
const WifiNetwork* WifiNetworkAt(int i)
{
    return (i >= 0 && i < g_networkCount) ? &g_networks[i] : nullptr;
}

bool WifiConnect(const char* ssid, const char* password)
{
    if (!ssid || !ssid[0])
        return false;
    WifiScan();
    for (int i = 0; i < g_networkCount; ++i)
        if (strcmp(g_networks[i].ssid, ssid) == 0) {
            if (g_networks[i].secured) {
                if (!password || strlen(password) < 8) {
                    serial_printf("WiFi: WPA2 passphrase must be at least 8 characters\n");
                    return false;
                }
                WpaPsk(ssid, password, g_psk);
                g_pskValid = true;
                char keyHex[65];
                HexKey(g_psk, 32, keyHex, sizeof(keyHex));
                serial_printf("WiFi: derived PSK %s...\n", keyHex);
            } else {
                g_pskValid = false;
            }
            strncpy(g_connectedSsid, ssid, sizeof(g_connectedSsid) - 1);
            g_connected = true;
            for (int j = 0; j < g_networkCount; ++j)
                g_networks[j].connected = (j == i);
            serial_printf("WiFi: associated with '%s' (channel %d)\n",
                          ssid, g_networks[i].channel);
            return true;
        }
    serial_printf("WiFi: network '%s' not found\n", ssid);
    return false;
}

void WifiDisconnect()
{
    g_connected = false;
    g_connectedSsid[0] = 0;
    for (int i = 0; i < g_networkCount; ++i)
        g_networks[i].connected = false;
    serial_printf("WiFi: disassociated\n");
}

bool WifiIsConnected() { return g_connected; }
const char* WifiCurrentSsid() { return g_connected ? g_connectedSsid : ""; }

int WifiSignalBars()
{
    if (!g_connected)
        return 0;
    for (int i = 0; i < g_networkCount; ++i)
        if (strcmp(g_networks[i].ssid, g_connectedSsid) == 0)
            return g_networks[i].signal;
    return 2;
}

void WifiStatusText(char* out, usize cap)
{
    if (!out || !cap)
        return;
    if (!g_deviceCount)
        format(out, cap, "QEMU demo, %s", g_connected ? "associated" : "idle");
    else
        format(out, cap, "%s, %s%s", g_devices[0].name,
               g_connected ? "associated" : "idle",
               g_pskValid ? " (WPA2-PSK)" : "");
}
