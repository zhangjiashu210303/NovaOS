#include "drv.h"
#include "format.h"
#include "serial.h"
#include "usb.h"

// Generic PCI driver registry.  Each detected function becomes a NovaDevice;
// registered drivers are offered every matching device at boot.
static const int MAX_DEVICES = 96;
static const int MAX_DRIVERS = 16;

static NovaDevice g_devices[MAX_DEVICES];
static int g_deviceCount = 0;
static NovaDriver* g_drivers[MAX_DRIVERS];
static int g_driverCount = 0;
static bool g_scanned = false;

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

static const char* class_name(u32 cls)
{
    switch (cls >> 8) {
    case 0x01: return "storage";
    case 0x02: return "network";
    case 0x03: return "display";
    case 0x04: return "multimedia";
    case 0x06: return "bridge";
    case 0x0C: return "serial-bus";
    default:   return "other";
    }
}

int DrvRegister(NovaDriver* driver)
{
    if (!driver || g_driverCount >= MAX_DRIVERS) return -1;
    for (int i = 0; i < g_driverCount; ++i)
        if (g_drivers[i] == driver) return i;
    g_drivers[g_driverCount] = driver;
    return g_driverCount++;
}

static int generic_init(NovaDevice* dev)
{
    serial_printf("Drv: generic driver attached to %s [%04x:%04x]\n",
                  dev->name, dev->vendor, dev->device);
    return 0;
}

static NovaDriver g_generic = { "nova-generic", DRV_ANY, 0, 0, generic_init, nullptr };

void DrvInitAll()
{
    if (g_scanned) return;
    g_scanned = true;
    UsbInitDriver();
    DrvRegister(&g_generic);
    for (u32 bus = 0; bus < 256 && g_deviceCount < MAX_DEVICES; ++bus)
        for (u32 slot = 0; slot < 32 && g_deviceCount < MAX_DEVICES; ++slot)
            for (u32 func = 0; func < 8 && g_deviceCount < MAX_DEVICES; ++func) {
                u32 id = pci32((u8)bus, (u8)slot, (u8)func, 0);
                u16 vendor = (u16)(id & 0xFFFF), device = (u16)(id >> 16);
                if (!vendor || vendor == 0xFFFF) continue;
                u32 cls = pci32((u8)bus, (u8)slot, (u8)func, 8) >> 8;
                u32 cmd = pci32((u8)bus, (u8)slot, (u8)func, 4);
                pci_set32((u8)bus, (u8)slot, (u8)func, 4, cmd | 0x7);

                NovaDevice& d = g_devices[g_deviceCount++];
                d.vendor = vendor; d.device = device; d.classCode = cls;
                d.bus = (u8)bus; d.slot = (u8)slot; d.func = (u8)func;
                d.name = class_name(cls);
                d.irqLine = (u16)(pci32((u8)bus, (u8)slot, (u8)func, 0x3C) & 0xFF);
                d.mmioBase = 0; d.mmioSize = 0; d.enabled = true;
                u32 bar = pci32((u8)bus, (u8)slot, (u8)func, 0x10);
                if (bar & 1) {                       // I/O BAR
                    d.mmioBase = bar & 0xFFFFFFFCu;
                    d.mmioSize = 256;
                } else if (bar & 0xFFFFFFF0u) {     // memory BAR
                    d.mmioBase = bar & 0xFFFFFFF0u;
                    d.mmioSize = 0x1000;
                }
                for (int k = 0; k < g_driverCount; ++k) {
                    NovaDriver* drv = g_drivers[k];
                    if (drv->classFilter != DRV_ANY &&
                        (drv->classFilter & 0xFF) != (cls >> 8)) continue;
                    if (drv->vendor && drv->vendor != vendor) continue;
                    if (drv->device && drv->device != device) continue;
                    if (drv->init) drv->init(&d);
                }
            }
    serial_printf("Drv: enumerated %d PCI devices, %d drivers\n",
                  g_deviceCount, g_driverCount);
}

int DrvDeviceCount() { return g_deviceCount; }
NovaDevice* DrvDeviceAt(int i) { return i >= 0 && i < g_deviceCount ? &g_devices[i] : nullptr; }
int DrvDriverCount() { return g_driverCount; }
const char* DrvDriverName(int i)
{
    return i >= 0 && i < g_driverCount ? g_drivers[i]->name : nullptr;
}

void DrvInfo(char* out, usize cap)
{
    usize o = 0;
    auto add = [&](const char* s, usize n) {
        for (usize i = 0; i < n && o + 1 < cap; ++i) out[o++] = s[i];
    };
    char line[160];
    format(line, sizeof(line), "Drivers: %d   PCI devices: %d\n",
           g_driverCount, g_deviceCount);
    add(line, strlen(line));
    for (int i = 0; i < g_deviceCount && o + 40 < cap; ++i) {
        NovaDevice& d = g_devices[i];
        format(line, sizeof(line), "  %02x:%02x.%x  %-12s %04x:%04x  BAR=%p IRQ=%u\n",
               (u32)d.bus, (u32)d.slot, (u32)d.func, d.name,
               (u32)d.vendor, (u32)d.device, (void*)(usize)d.mmioBase, (u32)d.irqLine);
        add(line, strlen(line));
    }
    out[o] = 0;
}
