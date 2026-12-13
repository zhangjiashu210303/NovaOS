#include "heap.h"

static u8* g_heap_base = nullptr;
static usize g_heap_size = 0;
static usize g_heap_used = 0;

void HeapInit(void* base, usize size)
{
    g_heap_base = (u8*)base;
    g_heap_size = size;
    g_heap_used = 0;
}

void* kmalloc_aligned(usize size, usize align)
{
    if (!g_heap_base || !size)
        return nullptr;
    if (align < 16) align = 16;

    u64 flags = irq_save();
    usize p = (g_heap_used + (align - 1)) & ~(align - 1);
    if (p + size > g_heap_size) {
        irq_restore(flags);
        return nullptr;
    }
    g_heap_used = p + size;
    void* result = g_heap_base + p;
    irq_restore(flags);
    return result;
}

void* kmalloc(usize size, usize align)
{
    return kmalloc_aligned(size, align);
}

void* kzalloc(usize size, usize align)
{
    void* p = kmalloc(size, align);
    if (p) memset(p, 0, size);
    return p;
}

void kfree(void* p) { (void)p; }

usize HeapUsed() { return g_heap_used; }
usize HeapCapacity() { return g_heap_size; }

void* operator new(usize size)
{
    return kmalloc(size, 16);
}

void* operator new[](usize size)
{
    return kmalloc(size, 16);
}

void operator delete(void* p) noexcept { (void)p; }
void operator delete[](void* p) noexcept { (void)p; }
void operator delete(void* p, usize) noexcept { (void)p; }
void operator delete[](void* p, usize) noexcept { (void)p; }
