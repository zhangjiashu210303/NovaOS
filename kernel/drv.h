#pragma once

#include "types.h"

// Minimal driver model: PCI enumeration plus register/init/IRQ hooks.  It is a
// foundation for hardware drivers rather than a Windows WDF binary ABI.
enum DrvClass {
    DRV_STORAGE = 0x01,
    DRV_NETWORK = 0x02,
    DRV_DISPLAY = 0x03,
    DRV_ANY     = 0xFF,
};

struct NovaDevice {
    const char* name;
    u16 vendor, device;
    u32 classCode;
    u8  bus, slot, func;
    u64 mmioBase;
    u32 mmioSize;
    u16 irqLine;
    bool enabled;
};

struct NovaDriver {
    const char* name;
    u32 classFilter;                    // DRV_* or DRV_ANY
    u16 vendor, device;                 // 0 = match any
    int  (*init)(NovaDevice* dev);
    void (*irq)(NovaDevice* dev);
};

int  DrvRegister(NovaDriver* driver);
void DrvInitAll();
int  DrvDeviceCount();
NovaDevice* DrvDeviceAt(int index);
int  DrvDriverCount();
const char* DrvDriverName(int index);
void DrvInfo(char* out, usize cap);
