#pragma once

#include "types.h"

// 1.44 MB floppy disk driver (PIO mode, no DMA).  Detected via CMOS type byte.
// Edge-triggered IRQ is avoided by polling the main status register.

struct FloppyInfo {
    u8  present;
    u8  type;        // CMOS floppy type code (0x04 = 1.44MB)
    u16 sectors;     // total sectors (2880 for 1.44MB)
};

// Probe CMOS and motor/controller. Returns 1 if a 1.44MB drive is present.
int  FloppyInit();
const FloppyInfo* FloppyInfoGet();

// Read/write one or more 512-byte sectors (CHS computed from LBA).
bool FloppyRead(u64 lba, u32 count, void* buf);
bool FloppyWrite(u64 lba, u32 count, const void* buf);
