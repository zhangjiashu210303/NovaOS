// Host-side unit test for the kernel heap (kernel/heap.cpp).
//
// Compiles the real allocator against libc's memset, so the free-list logic is
// exercised on Linux before anyone boots the image.  Run tools/tests/run.sh.
#include <cstdint>
#include <cstdio>

#include "../../kernel/heap.h"

extern "C" u64 irq_save() { return 0; }
extern "C" void irq_restore(u64) {}

#include "../../kernel/heap.cpp"

static int fails = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); ++fails; } } while (0)

int main()
{
    static unsigned char arena[1 << 20];
    memset(arena, 0xEE, sizeof(arena));
    HeapInit(arena, sizeof(arena));

    // Allocation, alignment, accounting and reuse.
    void* a = kmalloc(100, 16);
    CHECK(a && ((uintptr_t)a % 16) == 0, "16-byte alignment");
    memset(a, 0xAA, 100);
    CHECK(HeapUsed() == 100, "HeapUsed counts payload only");
    kfree(a);
    CHECK(HeapUsed() == 0, "HeapUsed returns to zero");
    void* a2 = kmalloc(100, 16);
    CHECK(a2 == a, "freed block is reused");
    kfree(a2);

    // Adjacent free blocks are coalesced into one larger block.
    void* b = kmalloc(1000, 16);
    void* c = kmalloc(1000, 16);
    kfree(b);
    kfree(c);
    void* big = kmalloc(1900, 16);
    CHECK(big != nullptr, "coalesced free space serves a larger block");

    // Page-aligned requests use absolute addresses, not arena offsets.
    void* p4k = kmalloc_aligned(100, 4096);
    CHECK(p4k && ((uintptr_t)p4k % 4096) == 0, "4096-byte alignment");
    memset(p4k, 0x55, 100);
    kfree(p4k);

    // Bad pointers are ignored rather than corrupting the list.
    int onStack = 0;
    kfree(&onStack);
    kfree(nullptr);
    kfree(big);
    kfree(big);                         // double free
    void* still = kmalloc(64, 16);
    CHECK(still != nullptr && HeapUsed() == 64, "heap still usable after bad frees");
    kfree(still);

    // Churn: repeated allocate/free must not exhaust the arena.
    bool ok = true;
    for (int i = 0; i < 2000; ++i) {
        void* x = kmalloc(4096, 16);
        void* y = kmalloc(777, 16);
        if (!x || !y) { ok = false; break; }
        memset(x, i & 0xFF, 4096);
        memset(y, i & 0xFF, 777);
        kfree(y);
        kfree(x);
    }
    CHECK(ok, "alloc/free churn does not exhaust the heap");
    CHECK(HeapUsed() == 0, "churn leaves nothing allocated");

    // Randomised churn with content checks (catches overlap and header bugs).
    struct Live { u8* p; usize n; u8 tag; } live[64];
    int nl = 0;
    unsigned seed = 12345;
    bool intact = true;
    for (int it = 0; it < 5000 && intact; ++it) {
        seed = seed * 1103515245u + 12345u;
        bool allocStep = (nl == 0) || ((seed >> 16) % 3 != 0);
        if (allocStep && nl < 64) {
            usize n = 1 + ((seed >> 8) % 8192);
            u8 tag = (u8)(it * 7 + 1);
            u8* q = (u8*)kmalloc(n, 16);
            if (!q) { intact = false; break; }
            memset(q, tag, n);
            live[nl++] = { q, n, tag };
        } else if (nl > 0) {
            int k = (int)((seed >> 12) % (unsigned)nl);
            for (usize i = 0; i < live[k].n; ++i)
                if (live[k].p[i] != live[k].tag) { intact = false; break; }
            kfree(live[k].p);
            live[k] = live[--nl];
        }
    }
    for (int i = 0; i < nl; ++i)
        kfree(live[i].p);
    CHECK(intact, "random churn keeps payloads intact");
    CHECK(HeapUsed() == 0, "random churn returns all memory");

    printf("heap_test: %s\n", fails ? "FAILED" : "all ok");
    return fails ? 1 : 0;
}
