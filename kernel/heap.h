#pragma once

#include "types.h"

void HeapInit(void* base, usize size);
void* kmalloc(usize size, usize align = 16);
void* kzalloc(usize size, usize align = 16);
void* kmalloc_aligned(usize size, usize align);
// Kernel heap is a bump allocator; kfree is a no-op kept for driver symmetry.
void  kfree(void* p);
usize HeapUsed();
usize HeapCapacity();
