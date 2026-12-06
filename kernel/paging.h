#pragma once

#include "types.h"

void PagingInit();
u64 PagingPhysLimit();

// Identity-map an arbitrary physical range (used to reach 64-bit PCI MMIO
// BARs that the firmware placed above the initial 8 GiB window).
bool PagingMapIdentity(u64 phys, u64 size);
