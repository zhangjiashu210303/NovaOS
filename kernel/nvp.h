#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// NVP — NovaOS Native Program
// ---------------------------------------------------------------------------
// A first-class executable format owned by NovaOS.  It is deliberately NOT
// PE/COFF and NOT ELF:
//
//   * no 'MZ' DOS stub, no 'PE\0\0' signature, no COFF section table
//   * no import directory, no base relocations, no TLS directory
//   * no DLL, no CRT, no Win32 API, no compatibility shim of any kind
//
// A program is a flat, position-independent image.  Its entry point receives a
// pointer to the fixed-layout NvpApi table and calls the kernel only through
// that table.  This keeps the ABI explicit and makes the format independent of
// any other operating system.
//
// On-disk layout (little-endian):
//
//   0x00   8   magic        'N','V','O','S','P','R','G', 0x01
//   0x08   4   headerSize   sizeof(NvpHeader) == 64
//   0x0c   4   abiVersion   NVP_ABI_VERSION
//   0x10   4   entryOff     entry offset from the image base
//   0x14   4   imageSize    bytes of image stored after the header
//   0x18   4   memSize      bytes to reserve (>= imageSize; tail is .bss)
//   0x1c   4   flags        must be 0
//   0x20   8   reloc        (count << 32) | byte offset of the relocation array
//   0x28   24  name         human readable name, NUL padded
//   0x40   ..  image        imageSize bytes of code/data
//
// The image is a flat, position-independent blob linked at address 0.  Any
// absolute slot left behind by a GOT is patched at load time from the
// relocation array that follows the image: a u32 image offset per entry, with
// the load base added to the eight bytes at that offset.  That is the entire
// relocation model — no import directory, no base relocation blocks, no
// dynamic linker.
//
// The loader copies the image into a fresh 16-byte aligned buffer, zeroes the
// .bss tail, then calls:
//
//     void nvp_main(const NvpApi* api);      // Microsoft x64 ABI: api in RCX
//
// Returning from nvp_main, or calling api->exit(code), ends the program.

enum : u32 {
    // flags bit 0: the image was linked for a fixed address and `reserved`
    // holds that address.  Such images carry no relocation list.
    NVP_FLAG_FIXED_BASE = 1u,

    // v1: print / print_int / exit / ticks / alloc / free / width / height /
    //     color / fill.
    // v2: appends text / text_width / text_height / clear / present / key /
    //     sleep / http_get / read_file so a program can draw a full window and
    //     load documents without touching any kernel-internal symbol.
    NVP_ABI_VERSION = 2,
    NVP_HEADER_SIZE = 64,
};

#define NVP_MAGIC_BYTES 'N','V','O','S','P','R','G', 0x01

NOVA_PACKED
struct NvpHeader {
    u8  magic[8];       // 0x00
    u32 headerSize;     // 0x08
    u32 abiVersion;     // 0x0c
    u32 entryOff;       // 0x10
    u32 imageSize;      // 0x14
    u32 memSize;        // 0x18
    u32 flags;          // 0x1c
    u64 reserved;       // 0x20
    char name[24];      // 0x28
};                      // 0x40
NOVA_PACKED_END

// Native service table.  Field order is ABI: programs index it directly, so
// never reorder existing entries — only append at the end.
struct NvpApi {
    u32   size;                                        // 0x00
    u32   version;                                     // 0x04
    void (*print)(const char* s);                      // 0x08
    void (*print_int)(i64 v);                          // 0x10
    void (*exit)(int code);                            // 0x18  does not return
    u64  (*ticks)();                                   // 0x20
    void* (*alloc)(u64 size);                          // 0x28
    void (*free)(void* p);                             // 0x30
    int  (*width)();                                   // 0x38
    int  (*height)();                                  // 0x40
    u32  (*color)(u8 r, u8 g, u8 b);                   // 0x48
    void (*fill)(i32 x, i32 y, i32 w, i32 h, u32 c);   // 0x50

    // --- ABI v2 -------------------------------------------------------------
    void (*text)(const char* s, i32 x, i32 y, u32 fg, int scale);  // 0x58
    int  (*text_width)(const char* s, int scale);                  // 0x60
    int  (*text_height)(int scale);                                // 0x68
    void (*clear)(u32 c);                                          // 0x70
    void (*present)();                                             // 0x78
    int  (*key)();                                                 // 0x80  -1 = none
    void (*sleep)(u32 ms);                                         // 0x88
    int  (*http_get)(const char* host, const char* path,
                     char* out, u64 cap);                          // 0x90  bytes or <0
    int  (*read_file)(const char* path, char* out, u64 cap);        // 0x98  bytes or <0
};

typedef void (*NvpEntry)(const NvpApi* api);

// True when `data` begins with the NVP magic (used by the shell's sniffing
// path and by the loader itself).
bool NvpIsImage(const void* data, usize size);

// Load and run an NVP image from the file system.  Returns 0 on a clean exit,
// negative on a loader error or a contained fault.
int  NvpRunFile(const char* path);

// Fault containment for a running NVP image (ring-0 exception).  Returns false
// when no NVP program is running, so the caller can try other handlers.
struct InterruptRegs;
bool NvpHandleFault(InterruptRegs* regs);

// Diagnostics for the most recent run.
int         NvpLastExit();
const char* NvpLastFault();
