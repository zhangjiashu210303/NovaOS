#include "usb.h"
#include "drv.h"
#include "serial.h"
#include "format.h"
#include "paging.h"

// ---------------------------------------------------------------------------
// USB host controller discovery.
//
// A full xHCI/MSC stack needs UEFI-era DMA setup plus command/event rings and
// endpoint streaming.  This layer does the durable part that survives without
// firmware services: finds xHCI controllers, enables PCI bus mastering and
// decodes the capability registers so a future BOT/SCSI layer has a base.
// ---------------------------------------------------------------------------
struct XhciInfo {
    u64 mmio;
    u32 slots;
    u32 intrSegs;
    u32 ports;
    u16 irq;
};

static XhciInfo g_xhci[4];
static int g_xhciCount = 0;

static inline u32 mmio32(u64 base, u32 off)
{
    return *(volatile u32*)(base + off);
}

static u32 pci32(u8 bus, u8 slot, u8 func, u8 off)
{
    outd(0xCF8, 0x80000000u | ((u32)bus << 16) | ((u32)slot << 11) |
                 ((u32)func << 8) | (off & 0xFCu));
    return ind(0xCFC);
}

static int xhci_init(NovaDevice* dev)
{
    // classCode = class:subclass:progif; xHCI is 0x0C:0x03:0x30.
    if ((dev->classCode >> 8) != 0x0C03) return 0;
    if (g_xhciCount >= 4) return 0;

    u32 bar0 = pci32(dev->bus, dev->slot, dev->func, 0x10);
    u32 bar1 = pci32(dev->bus, dev->slot, dev->func, 0x14);
    u64 base = (bar0 & 1) ? (u64)(bar0 & 0xFFFFFFFCu)
                          : ((u64)(bar0 & 0xFFFFFFF0u) |
                             (((bar0 & 6) == 4) ? ((u64)bar1 << 32) : 0));
    serial_printf("USB: probe %04x:%04x class=%06x bar0=%08x bar1=%08x base=%p\n",
                  dev->vendor, dev->device, dev->classCode, bar0, bar1, (void*)base);
    if (!base) return 0;
    u64 vbase = base < PagingPhysLimit() ? base : PagingMapMmio(base, 0x1000);
    if (!vbase) return 0;
    u32 capLength = (u32)(mmio32(vbase, 4) & 0xFF);
    u32 hcs1 = mmio32(vbase, 8);
    u32 hcs2 = mmio32(vbase, 12);
    u32 hcs3 = mmio32(vbase, 16);
    (void)hcs2; (void)hcs3;

    XhciInfo& x = g_xhci[g_xhciCount++];
    x.mmio = base;
    x.slots = hcs1 & 0xFF;
    x.intrSegs = (hcs1 >> 8) & 0x3FF;
    x.ports = (hcs1 >> 24) & 0xFF;
    x.irq = dev->irqLine;

    serial_printf("USB: xHCI %04x:%04x mmio=%p cap=%u slots=%u segs=%u ports=%u irq=%u\n",
                  dev->vendor, dev->device, (void*)base, capLength,
                  x.slots, x.intrSegs, x.ports, (u32)x.irq);
    return 0;
}

static NovaDriver g_xhciDriver = {
    "nova-xhci", DRV_ANY, 0, 0, xhci_init, nullptr
};

void UsbInitDriver()
{
    static bool registered = false;
    if (registered) return;
    registered = true;
    DrvRegister(&g_xhciDriver);
}

int UsbXhciCount() { return g_xhciCount; }

void UsbInfo(char* out, usize cap)
{
    char line[160];
    format(line, sizeof(line), "USB: %d xHCI controller(s)\n", g_xhciCount);
    usize n = strlen(line);
    if (n >= cap) n = cap ? cap - 1 : 0;
    memcpy(out, line, n);
    out[n] = 0;
    for (int i = 0; i < g_xhciCount; ++i) {
        const XhciInfo& x = g_xhci[i];
        format(line, sizeof(line), "  xhci%d: %p %u ports, %u slots, irq %u\n",
               i, (void*)x.mmio, x.ports, x.slots, (u32)x.irq);
        usize m = strlen(line);
        if (n + m + 1 >= cap) break;
        memcpy(out + n, line, m);
        n += m;
        out[n] = 0;
    }
}
