#pragma once

#include "types.h"

// Total usable physical RAM reported by the firmware memory map, captured
// before ExitBootServices.  This is the machine's real memory size, distinct
// from the fixed 64 MiB kernel heap.
u64 SystemMemoryBytes();
u32 SystemMemoryMb();

// Wall-clock time captured from UEFI at boot, advanced by the 100 Hz timer.
// Fields are filled in by SystemClockNow().
struct SystemTime {
    int year, month, day;
    int hour, minute, second;
};
void SystemClockNow(SystemTime* out);
