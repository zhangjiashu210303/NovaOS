#include "paging.h"
#include "heap.h"

// Identity-map the first 8 GiB with 2 MiB pages.  All QEMU devices used by
// NovaOS (GOP framebuffer, AC'97, PIIX3 IDE) live below 4 GiB, while the
// extra headroom makes UEFI allocations above 4 GiB harmless.
alignas(4096) static u64 g_pml4[512];
alignas(4096) static u64 g_pdpt[512];
alignas(4096) static u64 g_pd[8][512];

static const u64 PAGE_PRESENT = 1ULL << 0;
static const u64 PAGE_WRITE   = 1ULL << 1;
static const u64 PAGE_LARGE   = 1ULL << 7;

void PagingInit()
{
    memset(g_pml4, 0, sizeof(g_pml4));
    memset(g_pdpt, 0, sizeof(g_pdpt));
    memset(g_pd, 0, sizeof(g_pd));

    g_pml4[0] = (u64)&g_pdpt[0] | PAGE_PRESENT | PAGE_WRITE;

    for (int i = 0; i < 8; ++i) {
        g_pdpt[i] = (u64)&g_pd[i][0] | PAGE_PRESENT | PAGE_WRITE;
        for (int j = 0; j < 512; ++j) {
            u64 phys = ((u64)i << 30) + ((u64)j << 21);
            g_pd[i][j] = phys | PAGE_PRESENT | PAGE_WRITE | PAGE_LARGE;
        }
    }

    write_cr3((u64)&g_pml4[0]);
}

u64 PagingPhysLimit()
{
    return 8ULL << 30;
}

// ---------------------------------------------------------------------------
// Dynamic identity mapping for MMIO above the initial 8 GiB window.
//
// PCI devices with 64-bit BARs are commonly placed around 0x8000000000 or
// higher by OVMF.  We allocate PDPT/PD tables from the kernel heap (which is
// identity mapped) and install 2 MiB pages covering the requested range.
// ---------------------------------------------------------------------------
void PagingSetPresent(u64 phys, u64 size, bool present)
{
    if (!size)
        return;
    u64 start = phys & ~((1ULL << 21) - 1);
    u64 end = (phys + size + ((1ULL << 21) - 1)) & ~((1ULL << 21) - 1);
    for (u64 addr = start; addr < end; addr += (1ULL << 21)) {
        u32 pml4i = (u32)((addr >> 39) & 0x1FF);
        u32 pdpti = (u32)((addr >> 30) & 0x1FF);
        u32 pdi   = (u32)((addr >> 21) & 0x1FF);
        if (pml4i != 0 || pdpti >= 8)
            continue;
        if (!(g_pml4[0] & PAGE_PRESENT) || !(g_pdpt[pdpti] & PAGE_PRESENT))
            continue;
        u64& pde = g_pd[pdpti][pdi];
        if (!(pde & PAGE_LARGE))
            continue;
        if (present)
            pde |= PAGE_PRESENT;
        else
            pde &= ~PAGE_PRESENT;
    }
    write_cr3(read_cr3());          // drop stale TLB entries
}

bool PagingMapIdentity(u64 phys, u64 size)
{
    if (!size)
        return true;
    u64 start = phys & ~((1ULL << 21) - 1);
    u64 end = (phys + size + ((1ULL << 21) - 1)) & ~((1ULL << 21) - 1);
    bool changed = false;

    for (u64 addr = start; addr < end; addr += (1ULL << 21)) {
        u32 pml4i = (u32)((addr >> 39) & 0x1FF);
        u32 pdpti = (u32)((addr >> 30) & 0x1FF);
        u32 pdi   = (u32)((addr >> 21) & 0x1FF);

        u64* pdpt;
        u64* pd;
        if (pml4i == 0) {
            pdpt = g_pdpt;
            if (!(g_pml4[0] & PAGE_PRESENT))
                return false;
            if (pdpti < 8) {
                pd = g_pd[pdpti];
            } else {
                if (!(g_pdpt[pdpti] & PAGE_PRESENT)) {
                    u64* npd = (u64*)kmalloc_aligned(4096, 4096);
                    if (!npd)
                        return false;
                    memset(npd, 0, 4096);
                    g_pdpt[pdpti] = (u64)(usize)npd | PAGE_PRESENT | PAGE_WRITE;
                    changed = true;
                }
                pd = (u64*)(usize)(g_pdpt[pdpti] & ~0xFFFULL);
            }
        } else {
            if (!(g_pml4[pml4i] & PAGE_PRESENT)) {
                u64* npdpt = (u64*)kmalloc_aligned(4096, 4096);
                if (!npdpt)
                    return false;
                memset(npdpt, 0, 4096);
                g_pml4[pml4i] = (u64)(usize)npdpt | PAGE_PRESENT | PAGE_WRITE;
                changed = true;
            }
            pdpt = (u64*)(usize)(g_pml4[pml4i] & ~0xFFFULL);

            if (!(pdpt[pdpti] & PAGE_PRESENT)) {
                u64* npd = (u64*)kmalloc_aligned(4096, 4096);
                if (!npd)
                    return false;
                memset(npd, 0, 4096);
                pdpt[pdpti] = (u64)(usize)npd | PAGE_PRESENT | PAGE_WRITE;
                changed = true;
            }
            pd = (u64*)(usize)(pdpt[pdpti] & ~0xFFFULL);
        }

        u64 entry = addr | PAGE_PRESENT | PAGE_WRITE | PAGE_LARGE;
        if (pd[pdi] != entry) {
            pd[pdi] = entry;
            changed = true;
        }
    }

    if (changed)
        write_cr3(read_cr3());          // flush TLB
    return true;
}

// ---------------------------------------------------------------------------
// Higher-half MMIO window.  64-bit PCI BARs can be placed above 0x8000_0000_0000
// which is a non-canonical virtual address, so identity mapping them faults.
// We map them into the negative-half region (pml4[511]) where every address is
// canonical.  Each call claims one 2 MiB slot from a bump cursor.
// ---------------------------------------------------------------------------
static const u64 MMIO_VBASE = 0xFFFF800000000000ull;
static u64 g_mmioCursor = MMIO_VBASE + (64ULL << 30);

u64 PagingMapMmio(u64 phys, u64 size)
{
    if (!size) return 0;
    u64 pstart = phys & ~((1ULL << 21) - 1);
    u64 pend = (phys + size + ((1ULL << 21) - 1)) & ~((1ULL << 21) - 1);
    u64 vstart = g_mmioCursor & ~((1ULL << 21) - 1);
    g_mmioCursor = vstart + (pend - pstart) + (1ULL << 21);

    const int pml4i = (int)((vstart >> 39) & 0x1FF);
    if (!(g_pml4[pml4i] & PAGE_PRESENT)) {
        u64* npdpt = (u64*)kmalloc_aligned(4096, 4096);
        if (!npdpt) return 0;
        memset(npdpt, 0, 4096);
        g_pml4[pml4i] = (u64)(usize)npdpt | PAGE_PRESENT | PAGE_WRITE;
    }
    u64* pdpt = (u64*)(usize)(g_pml4[pml4i] & ~0xFFFULL);

    for (u64 p = pstart, v = vstart; p < pend; p += (1ULL << 21), v += (1ULL << 21)) {
        u32 pdpti = (u32)((v >> 30) & 0x1FF);
        u32 pdi   = (u32)((v >> 21) & 0x1FF);
        if (!(pdpt[pdpti] & PAGE_PRESENT)) {
            u64* npd = (u64*)kmalloc_aligned(4096, 4096);
            if (!npd) return 0;
            memset(npd, 0, 4096);
            pdpt[pdpti] = (u64)(usize)npd | PAGE_PRESENT | PAGE_WRITE;
        }
        u64* pd = (u64*)(usize)(pdpt[pdpti] & ~0xFFFULL);
        pd[pdi] = p | PAGE_PRESENT | PAGE_WRITE | PAGE_LARGE;
    }
    write_cr3(read_cr3());
    return vstart + (phys - pstart);
}
