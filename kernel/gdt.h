#pragma once

#include "types.h"

// x86-64 TSS layout (Intel SDM Vol 3A, Figure 2-7).  Every field MUST sit at
// its architectural byte offset: a natural-aligned u64 after the leading u32
// reserves 4 bytes of padding and shifts RSP0 to 0x08 and IST1 to 0x28, so the
// CPU would read garbage when it switches stacks on an outer-ring interrupt.
#pragma pack(push, 1)
struct Tss {
    u32 reserved0;    // 0x00
    u64 rsp0;         // 0x04
    u64 rsp1;         // 0x0c
    u64 rsp2;         // 0x14
    u64 reserved1;    // 0x1c
    u64 ist[7];       // 0x24..0x5b  (IST1 == ist[0])
    u32 reserved2;    // 0x5c
    u32 reserved3;    // 0x60
    u32 iomap_base;   // 0x64  (CPU consumes the low 16 bits)
};
#pragma pack(pop)

// GDT selectors.  Index = selector >> 3, RPL = selector & 3.
//   0x00 null
//   0x08 ring-0 code, 0x10 ring-0 data, 0x18 TSS (2 entries: 0x18/0x20)
//   0x28 ring-3 code, 0x30 ring-3 data   (DPL 3)
//   0x38 ring-2 code, 0x40 ring-2 data   (DPL 2)
//   0x48 ring-1 code, 0x50 ring-1 data   (DPL 1)
enum : u16 {
    SelNull       = 0x0000,
    SelRing0Code  = 0x0008,
    SelRing0Data  = 0x0010,
    SelTss        = 0x0018,
    SelRing3Code  = 0x0028,
    SelRing3Data  = 0x0030,
    SelRing2Code  = 0x0038,
    SelRing2Data  = 0x0040,
    SelRing1Code  = 0x0048,
    SelRing1Data  = 0x0050,
};

// Return a code/data selector for `ring` with its RPL set to `ring`, which is
// what IRETQ / the interrupt frame require for an outer-privilege return.
u16 GdtCodeSelector(int ring);
u16 GdtDataSelector(int ring);

void GdtInit(Tss* tss);
Tss* GdtTss();
