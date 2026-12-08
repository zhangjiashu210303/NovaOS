#pragma once

#include "types.h"

void HeapInit(void* base, usize size);
void* kmalloc(usize size, usize align = 16);
void* kzalloc(usize size, usize align = 16);
void* kmalloc_aligned(usize size, usize align);
// First-fit allocator with coalescing free lists; kfree() returns the block to
// the arena so repeated run/ls/window churn does not drain the heap.
void  kfree(void* p);
usize HeapUsed();
usize HeapCapacity();
