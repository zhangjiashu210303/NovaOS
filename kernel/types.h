#pragma once

#include <stdint.h>
#include <stddef.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   i8;
typedef int16_t  i16;
typedef int32_t  i32;
typedef int64_t  i64;
typedef size_t   usize;

#define NOVA_PACKED __pragma(pack(push, 1))
#define NOVA_PACKED_END __pragma(pack(pop))

template <typename T>
static inline T nova_min(T a, T b) { return a < b ? a : b; }

template <typename T>
static inline T nova_max(T a, T b) { return a > b ? a : b; }

static inline u32 align_up(u32 v, u32 a) { return (v + a - 1) & ~(a - 1); }
static inline u64 align_up64(u64 v, u64 a) { return (v + a - 1) & ~(a - 1); }

struct CpuIdResult {
    u32 eax;
    u32 ebx;
    u32 ecx;
    u32 edx;
};

extern "C" {
    u8  inb(u16 port);
    u16 inw(u16 port);
    u32 ind(u16 port);
    void outb(u16 port, u8 value);
    void outw(u16 port, u16 value);
    void outd(u16 port, u32 value);
    void io_wait();

    u64 read_cr0();
    void write_cr0(u64 value);
    u64 read_cr3();
    void write_cr3(u64 value);
    u64 read_cr4();
    void write_cr4(u64 value);
    u64 read_cr2();
    u64 read_msr(u32 msr);
    void write_msr(u32 msr, u64 value);
    u64 read_tsc();
    void cpuid_ex(u32 leaf, u32 subleaf, CpuIdResult* out);
    void fpu_init();
    void fxsave(void* area);
    void fxrstor(void* area);


    void gdt_flush(void* descriptor);
    u16  read_cs();
    void read_gdtr(void* out10);
    void read_idtr(void* out10);
    void gdt_load(void* descriptor);
    void load_cs(u16 selector);
    void load_segments(u16 selector);
    void idt_load(void* descriptor);
    void ltr(u16 selector);

    void cpu_idle();
    u64 irq_save();
    void irq_restore(u64 flags);
    u64 get_rsp();
    void context_switch(u64* saveSlot, u64 newRsp);
    // Switch to a fresh stack and enter fn(); never returns to the caller.
    void stack_call(u64 newTop, void (*fn)());
    void cpu_halt();
    // Single HLT that returns when an interrupt arrives (does not mask IF).
    void cpu_hlt();
    void cpu_cli();
    void cpu_sti();

    // Non-local jump used to return from a loaded PE program to its launcher.
    int  pe_setjmp(void* buf);
    void pe_longjmp(void* buf, int value);
}

// Freestanding string/memory helpers.  Implemented inline so MSVC never
// substitutes its own CRT intrinsics, which are unavailable in this image.
static inline void* memcpy(void* dst, const void* src, usize n)
{
    volatile u8* d = (volatile u8*)dst;
    const volatile u8* s = (const volatile u8*)src;
    for (usize i = 0; i < n; ++i)
        d[i] = s[i];
    return dst;
}

static inline void* memset(void* dst, int value, usize n)
{
    volatile u8* d = (volatile u8*)dst;
    u8 v = (u8)value;
    for (usize i = 0; i < n; ++i)
        d[i] = v;
    return dst;
}

static inline void memset32(void* dst, u32 value, usize count)
{
    volatile u32* d = (volatile u32*)dst;
    for (usize i = 0; i < count; ++i)
        d[i] = value;
}

static inline void* memmove(void* dst, const void* src, usize n)
{
    volatile u8* d = (volatile u8*)dst;
    const volatile u8* s = (const volatile u8*)src;
    if (d == s || !n)
        return dst;
    if (d < s) {
        for (usize i = 0; i < n; ++i)
            d[i] = s[i];
    } else {
        for (usize i = n; i > 0; --i)
            d[i - 1] = s[i - 1];
    }
    return dst;
}

static inline int memcmp(const void* a, const void* b, usize n)
{
    const volatile u8* x = (const volatile u8*)a;
    const volatile u8* y = (const volatile u8*)b;
    for (usize i = 0; i < n; ++i)
        if (x[i] != y[i])
            return (int)x[i] - (int)y[i];
    return 0;
}

static inline usize strlen(const char* s)
{
    usize n = 0;
    while (s[n])
        ++n;
    return n;
}

static inline int strcmp(const char* a, const char* b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static inline int strncmp(const char* a, const char* b, usize n)
{
    for (usize i = 0; i < n; ++i) {
        if (a[i] != b[i])
            return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
        if (!a[i])
            return 0;
    }
    return 0;
}

static inline char* strcpy(char* dst, const char* src)
{
    char* d = dst;
    while ((*d++ = *src++) != 0) {}
    return dst;
}

static inline char* strncpy(char* dst, const char* src, usize n)
{
    char* d = dst;
    for (usize i = 0; i < n; ++i) {
        d[i] = src[i];
        if (!src[i]) {
            for (++i; i < n; ++i)
                d[i] = 0;
            break;
        }
    }
    return dst;
}
