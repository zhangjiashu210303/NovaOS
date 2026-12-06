#pragma once

#include "types.h"

// x86-64 TSS layout (Intel SDM).  Ring-0 interrupts load RSP0 into RSP.
struct Tss {
    u32 reserved0;
    u64 rsp0;
    u64 rsp1;
    u64 rsp2;
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u32 reserved3;
    u32 iomap_base;
};

void GdtInit(Tss* tss);
Tss* GdtTss();
