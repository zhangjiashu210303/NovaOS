#pragma once
#include "types.h"

// 82077AA 1.44MB floppy disk controller (PIO mode).
struct FloppyInfo {
    u8  type;
    u32 sectors;       // total 512-byte sectors (2880 for 1.44MB)
    u32 sectorSize;
    char name[32];
};

int  FloppyInit();
const FloppyInfo* FloppyInfoGet();
bool FloppyRead(u64 lba, u32 count, void* buf);
bool FloppyWrite(u64 lba, u32 count, const void* buf);
