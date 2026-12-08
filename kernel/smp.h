#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// Multi-core bring-up on x86-64.
//
// The processor list comes from the ACPI MADT, the start-up sequence uses the
// local APIC (INIT-SIPI-SIPI) with a real-mode trampoline, and work is handed
// to the application processors through an atomic item counter so that the
// slowest core never decides the batch time.
// ---------------------------------------------------------------------------

typedef void (*SmpJobFn)(u32 index, u32 total, void* arg);

// Called once, after paging and the heap are up.
void SmpInit();

int  SmpCpuCount();       // processors described by the MADT, BSP included
int  SmpOnlineCount();    // processors that reached the AP idle loop
u32  SmpApWakeCount();    // how many times an AP was woken by an IPI
u32  SmpApicId(int index);
u64  SmpLapicBase();

// Run `total` items over every online core.  Returns the number of cores used.
int  SmpRunParallel(u32 total, SmpJobFn fn, void* arg);
void SmpRunSerial(u32 total, SmpJobFn fn, void* arg);

// Streaming vs cache-blocked vs strided access over the same 8 MiB buffer,
// plus a serial/parallel throughput comparison.  All figures are TSC cycles.
struct SmpBenchResult {
    u64 streamCycles;
    u64 blockedCycles;
    u64 stridedCycles;
    u64 serialCycles;
    u64 parallelCycles;
    u32 bytes;
    u32 blockBytes;
    int coresUsed;
    u64 checksum;
};
bool SmpBenchmark(SmpBenchResult* out);

void SmpInfo(char* out, usize cap);
