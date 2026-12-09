// ---------------------------------------------------------------------------
// Application-processor bring-up and the parallel work runtime.
//
// Sequence:  ACPI MADT -> local APIC -> copy the 16-bit trampoline to 0x6000
//            -> INIT-SIPI-SIPI -> AP enters long mode on the kernel CR3,
//            reloads the kernel GDT/IDT, then waits for work.
//
// Work distribution uses one atomic counter: every core, BSP included, pops
// items until the batch is empty, so a slow core cannot decide the wall clock.
// ---------------------------------------------------------------------------
#include "smp.h"
#include "cpu.h"
#include "heap.h"
#include "format.h"
#include "paging.h"
#include "idt.h"
#include "format.h"
#include "power.h"
#include "serial.h"

extern "C" void SmpApMain(u64 index);
extern "C" void ap_wakeup_stub();

extern "C" {
extern u8  ap_trampoline_start[];
extern u8  ap_trampoline_end[];
extern u64 ap_cr3, ap_stack, ap_entry, ap_index;
}

// --- local APIC -------------------------------------------------------------
enum : u32 {
    LapicId       = 0x020,
    LapicTpr      = 0x080,
    LapicEoi      = 0x0B0,
    LapicSvr      = 0x0F0,
    LapicEsr      = 0x280,
    LapicIcrLow   = 0x300,
    LapicIcrHigh  = 0x310,
};

enum : u32 { ApWakeVector = 0xF1 };

enum : u64 {
    MsrApicBase = 0x1B,
    ApTrampolineBase = 0x6000,
    ApStackSize = 16384,
};

struct SmpCpuDesc {
    u8  apicId;
    u8  enabled;
    u8  bsp;
    u8  pad;
};

static SmpCpuDesc g_cpus[16];
static int  g_ncpu = 1;
static u64  g_lapicPhys = 0xFEE00000ULL;
static u64  g_lapicBase = 0;
static u32  g_bspApicId = 0;
static bool g_ready = false;

static u8   g_gdtr[10];
static u8   g_idtr[10];
static u16  g_kernelCs = 0x08;

// --- shared work state ------------------------------------------------------
static SmpJobFn g_job = nullptr;
static void*    g_jobArg = nullptr;
static u32      g_items = 0;
static volatile u32 g_nextItem = 0;
static volatile u32 g_finished = 0;
static volatile u32 g_epoch = 0;
static volatile u32 g_online = 1;
static volatile u32 g_started = 0;
static volatile u32 g_apWakes = 0;

// --- tiny physical readers --------------------------------------------------
static inline u8  p8(u64 p)  { return *(volatile u8*)(usize)p; }
static inline u16 p16(u64 p) { return *(volatile u16*)(usize)p; }
static inline u32 p32(u64 p) { return *(volatile u32*)(usize)p; }
static inline u64 p64(u64 p) { return *(volatile u64*)(usize)p; }

static bool sig4(u64 p, const char* s)
{
    return p8(p) == (u8)s[0] && p8(p + 1) == (u8)s[1] &&
           p8(p + 2) == (u8)s[2] && p8(p + 3) == (u8)s[3];
}

static inline void pause_cpu() { __builtin_ia32_pause(); }

// --- MADT -------------------------------------------------------------------
static void parse_madt(u64 madt)
{
    u32 len = p32(madt + 4);
    if (len < 44 || len > (64u << 10))
        return;
    g_lapicPhys = p32(madt + 36);
    if (g_lapicPhys == 0)
        g_lapicPhys = 0xFEE00000ULL;

    u8  bspId = 0;
    CpuIdResult r;
    cpuid_ex(1, 0, &r);
    bspId = (u8)((r.ebx >> 24) & 0xFF);

    u64 p = madt + 44;
    u64 end = madt + len;
    while (p + 2 <= end) {
        u8 type = p8(p);
        u8 elen = p8(p + 1);
        if (elen < 2 || p + elen > end)
            break;
        if (type == 0 && elen >= 8) {
            u8 apicId = p8(p + 3);
            u32 flags = p32(p + 4);
            bool dup = false;
            for (int k = 0; k < g_ncpu; ++k)
                if (g_cpus[k].apicId == apicId)
                    dup = true;
            if (g_ncpu < 16 && !dup) {
                g_cpus[g_ncpu].apicId = apicId;
                g_cpus[g_ncpu].enabled = (flags & 1) ? 1 : 0;
                g_cpus[g_ncpu].bsp = (apicId == bspId) ? 1 : 0;
                ++g_ncpu;
            }
        } else if (type == 9 && elen >= 12) {
            // x2APIC entry: 32-bit id, ids above 255 are not used here but the
            // enabled flag still tells us the firmware expects them online.
            u32 xid = p32(p + 4);
            u32 flags = p32(p + 8);
            bool dup = false;
            for (int k = 0; k < g_ncpu; ++k)
                if (g_cpus[k].apicId == (u8)xid)
                    dup = true;
            if (g_ncpu < 16 && xid < 256 && !dup) {
                g_cpus[g_ncpu].apicId = (u8)xid;
                g_cpus[g_ncpu].enabled = (flags & 1) ? 1 : 0;
                g_cpus[g_ncpu].bsp = (xid == bspId) ? 1 : 0;
                ++g_ncpu;
            }
        }
        p += elen;
    }
    (void)bspId;
}

static void locate_madt()
{
    g_cpus[0] = { 0, 1, 1, 0 };
    g_ncpu = 1;

    u64 rsdp = PowerGetRsdp();
    if (!rsdp || !sig4(rsdp, "RSD "))
        return;
    u8 rev = p8(rsdp + 15);
    u64 rsdt = (rev >= 2) ? p64(rsdp + 24) : (u64)p32(rsdp + 16);
    if (!rsdt)
        return;
    bool xsdt = sig4(rsdt, "XSDT");
    if (!xsdt && !sig4(rsdt, "RSDT"))
        return;
    u32 len = p32(rsdt + 4);
    if (len < 36 || len > (1u << 20))
        return;
    u32 step = xsdt ? 8 : 4;
    for (u32 off = 36; off + step <= len; off += step) {
        u64 table = xsdt ? p64(rsdt + off) : (u64)p32(rsdt + off);
        if (!table)
            continue;
        if (sig4(table, "APIC")) {
            parse_madt(table);
            return;
        }
    }
}

// --- LAPIC ------------------------------------------------------------------
static inline u32 lapic_read(u32 off)
{
    return *(volatile u32*)(usize)(g_lapicBase + off);
}

static inline void lapic_write(u32 off, u32 value)
{
    *(volatile u32*)(usize)(g_lapicBase + off) = value;
}

static void lapic_delay(u32 loops)
{
    for (u32 i = 0; i < loops; ++i)
        pause_cpu();
}

static void lapic_init_bsp()
{
    u64 base = read_msr(MsrApicBase);
    base |= (1ULL << 11);                 // global enable
    write_msr(MsrApicBase, base);
    g_lapicBase = g_lapicPhys;
    PagingMapIdentity(g_lapicBase, 4096);
    lapic_write(LapicTpr, 0);
    lapic_write(LapicSvr, 0x1FF);         // spurious vector 0xFF, enabled
    lapic_write(LapicEsr, 0);
    lapic_write(LapicEsr, 0);
}

static bool lapic_wait_idle()
{
    for (u32 i = 0; i < 100000; ++i) {
        if ((lapic_read(LapicIcrLow) & (1u << 12)) == 0)
            return true;
        pause_cpu();
    }
    return false;
}

static void lapic_send(u8 apicId, u32 icrLow)
{
    lapic_write(LapicIcrHigh, (u32)apicId << 24);
    lapic_write(LapicIcrLow, icrLow);
    lapic_wait_idle();
}

// --- trampoline -------------------------------------------------------------
static void tramp_put64(usize offset, u64 value)
{
    *(volatile u64*)(usize)(ApTrampolineBase + offset) = value;
}

static void tramp_prepare(u64 cr3)
{
    usize size = (usize)(ap_trampoline_end - ap_trampoline_start);
    if (size == 0 || size > 3072)
        return;
    u8* dst = (u8*)(usize)ApTrampolineBase;
    for (usize i = 0; i < size; ++i)
        dst[i] = ap_trampoline_start[i];
    // The published symbols live at their link addresses; convert to offsets
    // inside the blob so the values land in the copied image.
    tramp_put64((usize)((u8*)&ap_cr3 - ap_trampoline_start), cr3);
    tramp_put64((usize)((u8*)&ap_entry - ap_trampoline_start),
                (u64)(usize)&SmpApMain);
}

// --- AP side ----------------------------------------------------------------
extern "C" void SmpApMain(u64 index)
{
    (void)index;
    gdt_load(g_gdtr);
    load_cs(g_kernelCs);
    load_segments(0x10);
    idt_load(g_idtr);

    write_msr(0xC0000101ULL, 0);          // GS base: no TEB on an AP
    lapic_write(LapicTpr, 0);
    lapic_write(LapicSvr, 0x1FF);
    lapic_write(LapicEsr, 0);

    __atomic_add_fetch(&g_online, 1, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&g_started, 1, __ATOMIC_SEQ_CST);

    u32 seen = 0;
    for (;;) {
        // Sleep until the BSP sends the wake-up IPI: a spinning AP would burn a
        // core for nothing and, under emulation, starve the bootstrap
        // processor of host time.
        while (__atomic_load_n(&g_epoch, __ATOMIC_ACQUIRE) == seen) {
            cpu_sti();
            cpu_hlt();
            cpu_cli();
            __atomic_add_fetch(&g_apWakes, 1, __ATOMIC_RELAXED);
        }
        seen = __atomic_load_n(&g_epoch, __ATOMIC_ACQUIRE);
        if (g_job) {
            for (;;) {
                u32 item = __atomic_fetch_add(&g_nextItem, 1, __ATOMIC_RELAXED);
                if (item >= g_items)
                    break;
                g_job(item, g_items, g_jobArg);
            }
        }
        __atomic_add_fetch(&g_finished, 1, __ATOMIC_SEQ_CST);
    }
}

// --- public API -------------------------------------------------------------
void SmpInit()
{
    if (g_ready)
        return;
    g_ready = true;

    locate_madt();
    lapic_init_bsp();

    g_kernelCs = read_cs();
    read_gdtr(g_gdtr);
    read_idtr(g_idtr);
    IdtSetVector(ApWakeVector, (u64)(usize)&ap_wakeup_stub);

    if (g_ncpu <= 1) {
        serial_printf("SMP: single processor (MADT lists %d)\n", g_ncpu);
        return;
    }

    tramp_prepare(read_cr3());

    int startedAp = 0;
    for (int i = 0; i < g_ncpu; ++i) {
        if (!g_cpus[i].enabled || g_cpus[i].bsp)
            continue;
        void* stack = kmalloc(ApStackSize, 16);
        if (!stack)
            break;
        u64 top = (u64)(usize)stack + ApStackSize - 64;
        tramp_put64((usize)((u8*)&ap_stack - ap_trampoline_start), top);
        tramp_put64((usize)((u8*)&ap_index - ap_trampoline_start), (u64)i);

        u32 before = __atomic_load_n(&g_started, __ATOMIC_ACQUIRE);
        u8 id = g_cpus[i].apicId;
        lapic_send(id, 0x00004500);        // INIT, assert, this AP only
        lapic_delay(4000000);
        lapic_send(id, 0x00004600 | 0x06); // SIPI, vector 6 (0x6000)
        lapic_delay(800000);
        lapic_send(id, 0x00004600 | 0x06);
        lapic_delay(800000);

        bool ok = false;
        for (u32 spin = 0; spin < 40000000u; ++spin) {
            if (__atomic_load_n(&g_started, __ATOMIC_ACQUIRE) != before) {
                ok = true;
                break;
            }
            pause_cpu();
            if ((spin & 0xFFFFF) == 0)
                lapic_delay(1000);
        }
        if (ok)
            ++startedAp;
    }

    serial_printf("SMP: %d/%d processors online (APs started: %d, LAPIC %p)\n",
                  SmpOnlineCount(), g_ncpu, startedAp,
                  (void*)(usize)g_lapicBase);
}

int SmpCpuCount() { return g_ncpu; }
int SmpOnlineCount() { return (int)__atomic_load_n(&g_online, __ATOMIC_ACQUIRE); }
u32 SmpApWakeCount() { return __atomic_load_n(&g_apWakes, __ATOMIC_ACQUIRE); }
u64 SmpLapicBase() { return g_lapicBase; }

u32 SmpApicId(int index)
{
    if (index < 0 || index >= g_ncpu)
        return 0;
    return g_cpus[index].apicId;
}

void SmpRunSerial(u32 total, SmpJobFn fn, void* arg)
{
    for (u32 i = 0; i < total; ++i)
        fn(i, total, arg);
}

int SmpRunParallel(u32 total, SmpJobFn fn, void* arg)
{
    int cores = SmpOnlineCount();
    if (cores <= 1 || total <= 1) {
        SmpRunSerial(total, fn, arg);
        return 1;
    }

    g_job = fn;
    g_jobArg = arg;
    g_items = total;
    g_nextItem = 0;
    g_finished = 0;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_add_fetch(&g_epoch, 1, __ATOMIC_RELEASE);
    // Wake the sleeping processors with a fixed delivery IPI to each of them.
    for (int i = 0; i < g_ncpu; ++i) {
        if (!g_cpus[i].enabled || g_cpus[i].bsp)
            continue;
        lapic_write(LapicIcrHigh, (u32)g_cpus[i].apicId << 24);
        lapic_write(LapicIcrLow, (u32)ApWakeVector);
        lapic_wait_idle();
    }

    // The bootstrap processor takes items too: with an atomic counter the
    // batch finishes when the last core, not the slowest one, drains it.
    for (;;) {
        u32 item = __atomic_fetch_add(&g_nextItem, 1, __ATOMIC_RELAXED);
        if (item >= g_items)
            break;
        fn(item, g_items, arg);
    }

    // Wait for the application processors, but never indefinitely: if a core
    // does not answer, the batch has already been drained by whoever was
    // running, so report the cores that actually took part.
    u64 deadline = TimerTicks() + 3;      // ~30 ms at 100 Hz
    while (__atomic_load_n(&g_finished, __ATOMIC_ACQUIRE) + 1 < (u32)cores) {
        if (TimerTicks() >= deadline)
            break;
        pause_cpu();
    }
    u32 tookPart = __atomic_load_n(&g_finished, __ATOMIC_ACQUIRE) + 1;
    g_job = nullptr;
    return tookPart > (u32)cores ? cores : (int)tookPart;
}

void SmpInfo(char* out, usize cap)
{
    format(out, cap,
           "SMP: %d/%d processors online\n"
           "  local APIC   %p\n"
           "  trampoline   %p (real mode -> long mode)\n"
           "  topology     %d core(s), %d thread(s), %u B lines\n",
           SmpOnlineCount(), g_ncpu, (void*)(usize)g_lapicBase,
           (void*)(usize)ApTrampolineBase, CpuPhysicalCount(),
           CpuLogicalCount(), CpuCacheLineSize());
}

// --- benchmark --------------------------------------------------------------
static u8*  g_buf = nullptr;
static u32  g_bufBytes = 0;
static u32  g_itemsPerJob = 0;
static u32  g_chunkBytes = 0;
static u64  g_sums[256];

// Four passes per chunk: the batch then spends long enough in the cores that
// the wake-up latency of the application processors stops dominating the
// measurement.
static const int kBenchRounds = 4;

static u64 fnv_chunk(const u8* p, u32 bytes)
{
    u64 h = 0xCBF29CE484222325ULL;
    u32 n = bytes / 8;
    const u64* q = (const u64*)p;
    for (int r = 0; r < kBenchRounds; ++r)
        for (u32 i = 0; i < n; ++i) {
            h ^= q[i];
            h *= 0x100000001B3ULL;
        }
    return h;
}

static void job_fnv(u32 index, u32 total, void* arg)
{
    (void)arg;
    const u8* p = g_buf + (u64)index * g_chunkBytes;
    if (index + 1 == total) {
        u32 tail = g_bufBytes - index * g_chunkBytes;
        g_sums[index & 255] = fnv_chunk(p, tail);
    } else {
        g_sums[index & 255] = fnv_chunk(p, g_chunkBytes);
    }
}

bool SmpBenchmark(SmpBenchResult* out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!g_buf) {
        g_bufBytes = 8u << 20;
        g_buf = (u8*)kmalloc(g_bufBytes, 4096);
        if (!g_buf) {
            g_bufBytes = 2u << 20;
            g_buf = (u8*)kmalloc(g_bufBytes, 4096);
        }
        if (!g_buf)
            return false;
        // Touch every page so the measurement is not dominated by first-touch
        // page faults (there is no demand paging here, but it also warms the
        // caches with a known pattern).
        for (u32 i = 0; i < g_bufBytes; i += 8)
            *(u64*)(g_buf + i) = (u64)i * 0x9E3779B97F4A7C15ULL;
    }

    // Work in L2-sized chunks: that is the part of the hierarchy a sequential
    // scan can actually keep resident while the streams drain through L3.
    u32 l2 = CpuCacheSizeKB(2, 0);
    u32 chunk = l2 ? (l2 * 1024) / 2 : 65536;
    if (chunk < 16384)
        chunk = 16384;
    if (chunk > 262144)
        chunk = 262144;
    while (g_bufBytes % chunk)
        chunk >>= 1;
    g_chunkBytes = chunk;
    u32 items = g_bufBytes / chunk;
    if (items > 256)
        items = 256;

    u64 t0 = read_tsc();
    SmpRunSerial(items, job_fnv, nullptr);
    u64 t1 = read_tsc();
    out->serialCycles = t1 - t0;

    t0 = read_tsc();
    out->coresUsed = SmpRunParallel(items, job_fnv, nullptr);
    t1 = read_tsc();
    out->parallelCycles = t1 - t0;

    u64 sum = 0;
    for (u32 i = 0; i < items; ++i)
        sum += g_sums[i & 255];
    out->checksum = sum;
    out->bytes = g_bufBytes;
    out->blockBytes = chunk;

    // Streaming: sequential 64-bit reads, one pass over the buffer.
    volatile u64 acc = 0;
    const u64* q = (const u64*)g_buf;
    u32 n = g_bufBytes / 8;
    t0 = read_tsc();
    u64 s = 0;
    for (u32 i = 0; i < n; ++i)
        s += q[i];
    t1 = read_tsc();
    out->streamCycles = t1 - t0;
    acc = s;

    // Strided: the same number of accesses, one element every 4 KiB, which is
    // a different cache set each time and defeats the prefetcher.
    const u64* base = (const u64*)g_buf;
    t0 = read_tsc();
    u64 s2 = 0;
    for (u32 i = 0; i < n; ++i)
        s2 += base[(u64)i * 512 % n];         // same load count, 4 KiB stride
    t1 = read_tsc();
    out->stridedCycles = t1 - t0;
    acc = acc + s2;

    // Blocked: walk the buffer in L1-sized tiles, exactly the access pattern a
    // cache-aware loop uses.
    u32 tile = CpuCacheSizeKB(1, 1) ? (CpuCacheSizeKB(1, 1) * 1024) / 2 : 16384;
    if (tile < 1024)
        tile = 1024;
    u32 tileQwords = tile / 8;
    if (tileQwords == 0)
        tileQwords = 128;
    t0 = read_tsc();
    u64 s3 = 0;
    for (u32 blockStart = 0; blockStart < n; blockStart += tileQwords) {
        u32 blockEnd = blockStart + tileQwords;
        if (blockEnd > n)
            blockEnd = n;
        for (u32 i = blockStart; i < blockEnd; ++i) {
            if ((i & 15) == 0)
                __builtin_prefetch(&q[i + 64], 0, 1);
            s3 += q[i];
        }
    }
    t1 = read_tsc();
    out->blockedCycles = t1 - t0;
    acc = acc + s3;

    return true;
}
