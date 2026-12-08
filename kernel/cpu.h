#pragma once

#include "types.h"

// CPU topology and cache hierarchy, read from CPUID.  Everything here reflects
// real hardware (leaf 4 / 0x8000001D deterministic cache parameters and leaf
// 0xB / 0x1F topology), not a hard-coded table.

struct CpuCache {
    u8  level;          // 1, 2, 3
    u8  kind;           // 1 = data, 2 = instruction, 3 = unified
    u16 lineSize;       // bytes per cache line
    u16 ways;
    u16 sharedBy;       // logical processors sharing this cache
    u32 sizeKB;
};

void CpuProbe();

const char* CpuVendor();
const char* CpuBrand();
int  CpuFamily();
int  CpuModel();
int  CpuStepping();
int  CpuLogicalCount();
int  CpuPhysicalCount();
u32  CpuCacheLineSize();

int  CpuCacheCount();
const CpuCache* CpuCacheAt(int index);
// Size of the cache at `level` in KiB; `kind` 0 = any, 1 = data, 3 = unified.
u32  CpuCacheSizeKB(int level, int kind);

// Human readable one-line summary, e.g. "4C/8T, L1D 32K, L2 256K, L3 8M".
void CpuSummary(char* out, usize cap);
