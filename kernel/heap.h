#pragma once

#include "types.h"

void HeapInit(void* base, usize size);
void* kmalloc(usize size, usize align = 16);
void* kzalloc(usize size, usize align = 16);
void* kmalloc_aligned(usize size, usize align);
usize HeapUsed();
usize HeapCapacity();
