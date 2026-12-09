#pragma once

#include "types.h"

void PagingInit();
u64 PagingPhysLimit();

// Identity-map an arbitrary physical range (used to reach 64-bit PCI MMIO
// BARs that the firmware placed above the initial 8 GiB window).
bool PagingMapIdentity(u64 phys, u64 size);
// Set or clear the present bit on the 2 MiB pages covering a physical range,
// then flush the TLB.  Used to build guard regions for native programs.
void PagingSetPresent(u64 phys, u64 size, bool present);

// Map a physical range into the canonical higher-half MMIO window and return
// the virtual base.  Use this for 64-bit PCI BARs above the canonical limit;
// identity mapping them would produce a non-canonical virtual address.
u64  PagingMapMmio(u64 phys, u64 size);
