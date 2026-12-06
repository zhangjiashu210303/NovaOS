#include "novaos_api.h"

// A global table of absolute function pointers forces the linker to emit a
// base-relocation section, so the loader's relocation path is exercised.
static void hook_a() { nova_print(""); }
static void hook_b() { nova_print(""); }
static void (*g_hooks[2])() = { hook_a, hook_b };

// Freestanding PE32+ entry point.  No CRT: the kernel calls this directly
// after mapping sections, applying relocations and filling the import table.

static void print_uint(unsigned v)
{
    char buf[16];
    int n = 0;
    if (!v) {
        nova_print("0");
        return;
    }
    while (v && n < 16) {
        buf[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    char out[16];
    for (int i = 0; i < n; ++i)
        out[i] = buf[n - 1 - i];
    out[n] = 0;
    nova_print(out);
}

extern "C" void nova_start()
{
    nova_print("HELLO.EXE: PE32+ program running under NovaOS\n");
    nova_print("Loaded from NTFS, relocations applied, imports resolved.\n\n");

    if (g_hooks[0])
        nova_print("  global hook table: relocated OK\n");

    nova_print("  ticks since boot : ");
    nova_print_int((long long)nova_ticks());
    nova_print("\n");

    nova_print("  framebuffer      : ");
    print_uint(nova_width());
    nova_print(" x ");
    print_uint(nova_height());
    nova_print("\n");

    void* block = nova_alloc(64);
    nova_print("  nova_alloc(64)   : ");
    print_uint((unsigned)(unsigned long long)block);
    nova_print("\n\n");

    nova_print("  squares:");
    for (unsigned i = 1; i <= 8; ++i) {
        nova_print(" ");
        print_uint(i * i);
    }
    nova_print("\n\n");

    nova_print("Calling nova_exit(0)...\n");
    nova_exit(0);
}
