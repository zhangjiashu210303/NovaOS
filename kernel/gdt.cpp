#include "gdt.h"

#pragma pack(push, 1)
struct GdtEntry {
    u16 limit_low;
    u16 base_low;
    u8  base_mid;
    u8  access;
    u8  granularity;
    u8  base_high;
};

struct GdtDescriptor {
    u16 size;
    u64 offset;
};
#pragma pack(pop)

// Descriptor indices:
//   0 null | 1 r0-code | 2 r0-data | 3-4 TSS
//   5 r3-code | 6 r3-data | 7 r2-code | 8 r2-data | 9 r1-code | 10 r1-data
// null, ring-0 code, ring-0 data, TSS low, TSS high,
// ring-3 code/data, ring-2 code/data, ring-1 code/data
alignas(16) static GdtEntry g_gdt[11];
static GdtDescriptor g_gdtr;
static Tss* g_tss = nullptr;

static void set_entry(GdtEntry& e, u32 base, u32 limit, u8 access, u8 gran)
{
    e.limit_low = (u16)(limit & 0xFFFF);
    e.base_low = (u16)(base & 0xFFFF);
    e.base_mid = (u8)((base >> 16) & 0xFF);
    e.access = access;
    e.granularity = (u8)(((limit >> 16) & 0x0F) | (gran & 0xF0));
    e.base_high = (u8)((base >> 24) & 0xFF);
}

// Access byte: P(1) | DPL(2) | S(1) | type(4).
//   code readable = 0xA, data read/write = 0x2, S=1 => base 0x9A / 0x92
//   DPL1 => +0x20, DPL2 => +0x40, DPL3 => +0x60
// Granularity: 0xAF = G|L|limit (64-bit code), 0xCF = G|D/B|limit (data).
void GdtInit(Tss* tss)
{
    g_tss = tss;
    memset(g_gdt, 0, sizeof(g_gdt));

    set_entry(g_gdt[0], 0, 0, 0, 0);
    // 0x08: 64-bit ring-0 code / 0x10: ring-0 data
    set_entry(g_gdt[1], 0, 0xFFFFF, 0x9A, 0xAF);
    set_entry(g_gdt[2], 0, 0xFFFFF, 0x92, 0xCF);
    // 0x18: 64-bit TSS (available), occupies two descriptors
    u64 base = (u64)(usize)tss;
    u32 lim = sizeof(Tss) - 1;
    set_entry(g_gdt[3], (u32)base, lim, 0x89, 0x00);
    g_gdt[4].limit_low = (u16)((base >> 32) & 0xFFFF);
    g_gdt[4].base_low = (u16)((base >> 48) & 0xFFFF);
    g_gdt[4].base_mid = 0;
    g_gdt[4].access = 0;
    g_gdt[4].granularity = 0;
    g_gdt[4].base_high = 0;

    // Outer rings.  L=1 keeps them 64-bit code segments; IA-32e honours DPL
    // on IRET even though most kernels only use CPL 0 and 3.
    set_entry(g_gdt[5], 0, 0xFFFFF, 0xFA, 0xAF);   // 0x28 ring-3 code
    set_entry(g_gdt[6], 0, 0xFFFFF, 0xF2, 0xCF);   // 0x30 ring-3 data
    set_entry(g_gdt[7], 0, 0xFFFFF, 0xDA, 0xAF);   // 0x38 ring-2 code
    set_entry(g_gdt[8], 0, 0xFFFFF, 0xD2, 0xCF);   // 0x40 ring-2 data
    set_entry(g_gdt[9], 0, 0xFFFFF, 0xBA, 0xAF);   // 0x48 ring-1 code
    set_entry(g_gdt[10], 0, 0xFFFFF, 0xB2, 0xCF);  // 0x50 ring-1 data

    g_gdtr.size = (u16)(sizeof(g_gdt) - 1);
    g_gdtr.offset = (u64)&g_gdt[0];
    gdt_flush(&g_gdtr);
    ltr(0x18);
    tss->iomap_base = sizeof(Tss);
}

u16 GdtCodeSelector(int ring)
{
    switch (ring) {
        case 1: return SelRing1Code | 1;
        case 2: return SelRing2Code | 2;
        case 3: return SelRing3Code | 3;
        default: return SelRing0Code;
    }
}

u16 GdtDataSelector(int ring)
{
    switch (ring) {
        case 1: return SelRing1Data | 1;
        case 2: return SelRing2Data | 2;
        case 3: return SelRing3Data | 3;
        default: return SelRing0Data;
    }
}

Tss* GdtTss() { return g_tss; }
