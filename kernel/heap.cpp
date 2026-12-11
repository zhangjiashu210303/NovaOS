#include "heap.h"

// Kernel heap: first-fit allocator over one physically contiguous block.
//
// Every block lives in a single address-ordered doubly linked list (free and
// allocated blocks together), which lets kfree() merge with either neighbour.
// A 64-byte header sits immediately before the payload, so a caller's pointer
// is enough to find it.  Requests that need more than 16-byte alignment insert
// padding between the block start and the header; `lead` records that distance
// so merges still find the true block start.
//
// HeapInit() still sets the arena up in one shot, but freed memory is reused
// instead of being lost, so repeated ls/run/window churn no longer drains the
// heap permanently.

namespace {

constexpr u64  HEAP_MAGIC = 0x4E4F564148454150ULL;   // "NOVAHEAP"
constexpr u32  BLOCK_FREE = 1;
constexpr usize HDR_SIZE  = 64;                      // header + padding to 16
constexpr usize MIN_SPLIT = HDR_SIZE + 32;           // smallest useful split

struct Block {
    usize  span;        // block end - this header
    usize  lead;        // block start -> this header (alignment padding)
    usize  size;        // payload bytes currently allocated
    Block* next;        // address-ordered list, higher address
    Block* prev;
    u64    magic;
    u32    flags;
    u32    reserved;
};
static_assert(sizeof(Block) <= HDR_SIZE, "heap header must fit HDR_SIZE");

u8*    g_base = nullptr;
usize  g_size = 0;
usize  g_bump = 0;        // first byte never handed out
usize  g_used = 0;        // payload bytes currently allocated
Block* g_first = nullptr;

usize align_up(usize v, usize a)
{
    if (a <= 1)
        return v;
    if ((a & (a - 1)) == 0)
        return (v + a - 1) & ~(a - 1);
    usize rem = v % a;
    return rem ? v + (a - rem) : v;
}

inline u8* block_start(Block* b) { return (u8*)b - b->lead; }
inline u8* block_end(Block* b)   { return (u8*)b + b->span; }

// A node is trustworthy only if it points inside the arena and carries the
// magic.  Corruption here used to walk into unmapped memory (the NVP loader
// unmaps low addresses), so validate before dereferencing link fields.
static inline bool block_ok(const Block* b)
{
    return b && (u8*)b >= g_base && (u8*)b + HDR_SIZE <= g_base + g_size &&
           b->magic == HEAP_MAGIC;
}

void list_insert(Block* b)
{
    Block* cur = g_first;
    Block* prev = nullptr;
    while (block_ok(cur) && (usize)cur < (usize)b) {
        prev = cur;
        cur = cur->next;
    }
    if (!block_ok(cur)) cur = nullptr;   // drop a corrupt tail rather than write through it
    b->prev = prev;
    b->next = cur;
    if (prev) prev->next = b;
    else      g_first = b;
    if (cur)  cur->prev = b;
}

void list_remove(Block* b)
{
    Block* p = block_ok(b->prev) ? b->prev : nullptr;
    Block* n = block_ok(b->next) ? b->next : nullptr;
    if (p) p->next = n;
    else   g_first = n;
    if (n) n->prev = p;
    b->next = nullptr;
    b->prev = nullptr;
}

// Split `b` so that the front keeps `need` bytes (from its block start) and the
// tail becomes a new free block.  The tail header starts right after the
// payload, so it is naturally aligned to the caller's alignment.
Block* split_tail(Block* b, usize need)
{
    // `need` is measured from the *block start* (which sits `lead` bytes
    // before the header when alignment padding was inserted).  Placing the
    // split header at `b + need` would overshoot by `lead` -- catastrophic for
    // big-alignment blocks (e.g. the 2 MiB-aligned NVP stack) whose lead can be
    // megabytes: the new header lands outside the block and overwrites a
    // neighbour's next/prev pointers, corrupting the free list.  Anchor on the
    // true block start instead.
    u8* start = block_start(b);
    u8* tail = start + need;
    Block* nb = (Block*)tail;
    nb->span = (usize)(block_end(b) - tail);
    nb->lead = 0;
    nb->size = 0;
    nb->magic = HEAP_MAGIC;
    nb->flags = BLOCK_FREE;
    nb->reserved = 0;
    list_insert(nb);
    b->span = (usize)(tail - (u8*)b);
    return nb;
}

void* alloc_locked(usize size, usize align)
{
    // First fit: walk the address-ordered list for a free block that can hold
    // an aligned payload of `size` bytes.  The payload of a free block starts
    // at its existing header, so stricter alignment can only be served when
    // that address already satisfies it.
    for (Block* b = g_first; block_ok(b); b = b->next) {
        if (!(b->flags & BLOCK_FREE))
            continue;
        u8* payload = (u8*)b + HDR_SIZE;
        if ((usize)payload % align)
            continue;
        u8* start = block_start(b);
        usize need = align_up((usize)(payload - start) + size, 16);
        // b->span is measured from the header; the block really starts `lead`
        // bytes earlier, so its full extent from `start` is span+lead.
        usize total = b->span + b->lead;
        if (need > total)
            continue;
        if (total - need >= MIN_SPLIT)
            split_tail(b, need);
        b->lead = (usize)((u8*)b - start);
        b->size = size;
        b->flags &= ~BLOCK_FREE;
        g_used += size;
        return payload;
    }

    // Nothing reusable: carve the block off the never-used tail.  Alignment is
    // computed on absolute addresses so the payload is aligned even when the
    // arena itself is not a multiple of `align`.
    usize baseAddr = (usize)g_base;
    usize payloadAbs = align_up(baseAddr + g_bump + HDR_SIZE, align);
    usize hdr = payloadAbs - HDR_SIZE - baseAddr;
    usize pad = hdr - g_bump;
    usize end = align_up(baseAddr + hdr + HDR_SIZE + size, 16) - baseAddr;
    if (end > g_size)
        return nullptr;

    Block* b = (Block*)(g_base + hdr);
    b->span = end - hdr;
    b->lead = pad;
    b->size = size;
    b->magic = HEAP_MAGIC;
    b->flags = 0;
    b->reserved = 0;
    list_insert(b);

    g_bump = align_up(end, 16);
    g_used += size;
    return (u8*)b + HDR_SIZE;
}

}  // namespace

void HeapInit(void* base, usize size)
{
    g_base = (u8*)base;
    g_size = size;
    g_bump = 0;
    g_used = 0;
    g_first = nullptr;
}

void* kmalloc_aligned(usize size, usize align)
{
    if (!g_base || !size)
        return nullptr;
    if (align < 16) align = 16;

    u64 flags = irq_save();
    void* p = alloc_locked(size, align);
    irq_restore(flags);
    return p;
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

void kfree(void* p)
{
    if (!p || !g_base)
        return;
    if ((u8*)p < g_base || (u8*)p >= g_base + g_size)
        return;

    u64 flags = irq_save();

    Block* b = (Block*)((u8*)p - HDR_SIZE);
    if (b->magic != HEAP_MAGIC || (b->flags & BLOCK_FREE) ||
        (u8*)b + HDR_SIZE != (u8*)p || b->size == 0) {
        // Double free or a pointer the heap never handed out.  Ignoring it
        // keeps the list intact; corrupting it would take down the machine.
        irq_restore(flags);
        return;
    }

    g_used -= b->size;
    b->size = 0;
    b->flags |= BLOCK_FREE;

    // Merge with the previous free neighbour.
    Block* prev = block_ok(b->prev) ? b->prev : nullptr;
    if (prev && (prev->flags & BLOCK_FREE) && block_end(prev) == block_start(b)) {
        prev->span = (usize)(block_end(b) - (u8*)prev);
        list_remove(b);
        b = prev;
    }

    // Merge with the next free neighbour.
    Block* next = block_ok(b->next) ? b->next : nullptr;
    if (next && (next->flags & BLOCK_FREE) && block_end(b) == block_start(next)) {
        b->span = (usize)(block_end(next) - (u8*)b);
        list_remove(next);
    }

    irq_restore(flags);
}

usize HeapUsed() { return g_used; }
usize HeapCapacity() { return g_size; }

void* operator new(usize size)
{
    return kmalloc(size, 16);
}

void* operator new[](usize size)
{
    return kmalloc(size, 16);
}

void operator delete(void* p) noexcept { kfree(p); }
void operator delete[](void* p) noexcept { kfree(p); }
void operator delete(void* p, usize) noexcept { kfree(p); }
void operator delete[](void* p, usize) noexcept { kfree(p); }
