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

// null, ring-0 code, ring-0 data, TSS low, TSS high
alignas(16) static GdtEntry g_gdt[5];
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

void GdtInit(Tss* tss)
{
    g_tss = tss;
    memset(g_gdt, 0, sizeof(g_gdt));

    set_entry(g_gdt[0], 0, 0, 0, 0);
    // 0x08: 64-bit ring-0 code
    set_entry(g_gdt[1], 0, 0xFFFFF, 0x9A, 0xAF);
    // 0x10: ring-0 data
    set_entry(g_gdt[2], 0, 0xFFFFF, 0x92, 0xCF);
    // 0x18: 64-bit TSS (available), occupies two descriptors
    u64 base = (u64)(usize)tss;
    u32 lim = sizeof(Tss) - 1;
    set_entry(g_gdt[3], (u32)base, lim, 0xE9, 0x00);
    g_gdt[4].limit_low = (u16)((base >> 32) & 0xFFFF);
    g_gdt[4].base_low = (u16)((base >> 48) & 0xFFFF);
    g_gdt[4].base_mid = 0;
    g_gdt[4].access = 0;
    g_gdt[4].granularity = 0;
    g_gdt[4].base_high = 0;

    g_gdtr.size = (u16)(sizeof(g_gdt) - 1);
    g_gdtr.offset = (u64)&g_gdt[0];
    gdt_flush(&g_gdtr);
    ltr(0x18);
    tss->iomap_base = sizeof(Tss);
}

Tss* GdtTss() { return g_tss; }
