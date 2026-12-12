#pragma once

#include "types.h"

// Forward declaration for the extended v5 header used by TLS + NVL imaging.
struct NvpHeaderV5;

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
    // v3: appends pixel / line / rect / round_rect / gradient / alpha fills /
    //     text shadow / CJK text / icon blit / clip / blend so a program can
    //     render a real document or web page with the same primitives the
    //     window manager uses.  Every v2 entry keeps its offset: old images
    //     read `version` and only touch the first 160 bytes.
    // v4: appends the writable filesystem, wall clock, randomness and
    //     process args/env — the substrate a Rust `std` compatibility layer
    //     needs so large programs (WordCraft-class) can run as native NVP
    //     images.  Again every old entry keeps its offset.
    // v5: adds TLS initialization + shared-library (NVL) loading.  Programs
    //     may use a 96-byte extended header to describe their PT_TLS image;
    //     the loader sets up FS.base before entering the program so Rust
    //     `thread_local!` works.  The NvpApi table gains set_tls/load_lib/
    //     get_export/unload_lib at the end.  All old offsets are preserved.
    // v6: appends the system TrueType face (float.ttf/.ttc loaded from the
    // ESP root by the kernel).  Programs can draw glyphs at any pixel size
    // without the 8x16 bitmap font's integer scaling.  Old offsets preserved.
    NVP_ABI_VERSION = 6,
    NVP_HEADER_SIZE = 64,
    NVP_HEADER_SIZE_V5 = 96,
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

// --- ABI v5 extended header -------------------------------------------------
// A v5 image sets headerSize=96.  Bytes 0..64 are the classic header above;
// the loader reads the TLS descriptor only when abiVersion>=5.  `tlsOff` is a
// byte offset from the image base to a copy of the PT_TLS initialization image
// that mknvp_elf.py appends after the relocation table.  tlsFileSize is the
// PT_TLS p_filesz (.tdata), tlsMemSize the p_memsz (.tdata+.tbss), tlsAlign the
// p_align.  All zero means "no TLS" (v1-v4 programs are unaffected).
NOVA_PACKED
struct NvpHeaderV5 {
    NvpHeader base;        // 0x00 .. 0x40
    u32 tlsOff;            // 0x40  image offset of PT_TLS init image, or 0
    u32 tlsFileSize;       // 0x44  p_filesz
    u32 tlsMemSize;        // 0x48  p_memsz
    u32 tlsAlign;          // 0x4c  p_align (0 => no TLS)
    u64 reserved2;         // 0x50  future use (NVL metadata anchor)
};                         // 0x58 .. rounded to 0x60 by headerSize=96
NOVA_PACKED_END

// --- NVL (NovaOS Library) ----------------------------------------------------
// A library is a position-independent image in the same format as an NVP, but
// with magic 'N','V','O','S','L','I','B',0x01 and a function export table at a
// fixed image offset.  The loader maps it, applies RELATIVE relocations, sets
// up its TLS on first use, and keeps it resident.  The caller receives a
// pointer to the export table through api->load_lib / api->get_export.
enum : u32 {
    NVL_MAGIC_BYTES_A = 0x4C534F56u,   // 'NVOS' little-endian
    NVL_EXPORT_MAGIC  = 0x584C564Eu,   // 'NVLX' little-endian
    NVL_MAX_LIBS      = 16u,
};

NOVA_PACKED
struct NvlExportEntry {
    u32 nameOff;      // byte offset into the library's export-name blob
    u32 funcOff;      // byte offset from library image base to the function
};                    // 8 bytes
NOVA_PACKED_END

NOVA_PACKED
struct NvlExportTable {
    u32 magic;        // NVL_EXPORT_MAGIC
    u32 version;      // 1
    u32 count;        // number of entries
    u32 nameBlobOff;  // image offset of NUL-separated export names
    NvlExportEntry entries[];
};                    // 16 bytes + count*8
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

    // --- ABI v3 -------------------------------------------------------------
    void (*pixel)(i32 x, i32 y, u32 c);                                     // 0xa0
    void (*line)(i32 x0, i32 y0, i32 x1, i32 y1, u32 c);                    // 0xa8
    void (*line_width)(i32 x0, i32 y0, i32 x1, i32 y1, u32 c, i32 w);       // 0xb0
    void (*draw_rect)(i32 x, i32 y, i32 w, i32 h, u32 c, i32 thickness);    // 0xb8
    void (*round_rect)(i32 x, i32 y, i32 w, i32 h, i32 r, u32 c);           // 0xc0
    void (*round_rect_outline)(i32 x, i32 y, i32 w, i32 h, i32 r, u32 c,    // 0xc8
                               i32 thickness);
    void (*round_rect_alpha)(i32 x, i32 y, i32 w, i32 h, i32 r,             // 0xd0
                             u32 c, u8 alpha);
    void (*gradient_v)(i32 x, i32 y, i32 w, i32 h, u32 top, u32 bottom);    // 0xd8
    void (*fill_alpha)(i32 x, i32 y, i32 w, i32 h, u32 c, u8 alpha);        // 0xe0
    void (*text_shadow)(const char* s, i32 x, i32 y, u32 fg, u32 shadow,    // 0xe8
                        int scale);
    int  (*cjk_text)(const u16* utf16, int len, i32 x, i32 y, u32 fg,       // 0xf0
                     int scale);
    int  (*cjk_text_width)(const u16* utf16, int len, int scale);           // 0xf8
    void (*draw_icon)(i32 x, i32 y, i32 size, const u32* pixels,            // 0x100
                      int srcW, int srcH);
    void (*set_clip)(i32 x, i32 y, i32 w, i32 h);                           // 0x108
    void (*reset_clip)();                                                   // 0x110
    void (*blur_rect)(i32 x, i32 y, i32 w, i32 h, i32 radius);              // 0x118
    void (*present_rect)(i32 x, i32 y, i32 w, i32 h);                       // 0x120
    void (*set_small_font)(bool on);                                        // 0x128
    int  (*utf8_text_width)(const char* s, int scale);                      // 0x130

    // --- ABI v4: std substrate --------------------------------------------
    // Writable filesystem (backed by the kernel RamFs).  Return codes are
    // 0 on success and negative on failure; size/exists have their own
    // documented sentinel values.
    int  (*write_file)(const char* path, const char* data, u64 len,          // 0x138
                       bool append);
    int  (*create_file)(const char* path);                                  // 0x140
    int  (*delete_file)(const char* path);                                  // 0x148
    int  (*create_dir)(const char* path);                                   // 0x150
    i64  (*file_size)(const char* path);                                    // 0x158  -1 if absent
    int  (*file_exists)(const char* path);                                  // 0x160
    int  (*read_dir)(const char* path, char* out, u64 cap);                  // 0x168  entries written
    // Wall clock, milliseconds since the Unix epoch (real RTC at boot).
    u64  (*now_ms)();                                                       // 0x170
    // Monotonic nanoseconds for std::time::Instant.
    u64  (*now_ns)();                                                       // 0x178
    // Deterministic pseudo-random stream, seeded from boot time + rdtsc.
    u64  (*random_u64)();                                                   // 0x180
    // Process arguments / environment (a fixed set for NVP programs).
    int  (*argc)();                                                         // 0x188
    int  (*argv)(int index, char* out, u64 cap);                            // 0x190
    int  (*env_get)(const char* key, char* out, u64 cap);                   // 0x198

    // --- ABI v5: TLS + shared libraries ------------------------------------
    // Set up the calling program's FS.base / TCB from a PT_TLS image.  Called
    // once by the std bridge before any thread_local! access.  Returns 0 on
    // success, negative on allocation failure.
    int  (*set_tls)(const void* tlsImage, u32 fileSize, u32 memSize,        // 0x1a0
                    u32 align);
    // Load a library image from the file system.  Returns a handle (>0), or
    // negative on error.  The library stays resident until program exit.
    int  (*load_lib)(const char* path);                                     // 0x1a8
    // Resolve an exported function by name in a loaded library.  Returns the
    // absolute address (already relocated) or nullptr if not found.
    void* (*get_export)(int handle, const char* name);                      // 0x1b0
    // Get a pointer to the library's NvpApi-compatible service table that it
    // should use (the SAME table the program uses, so no duplicate services).
    const void* (*lib_api)();                                               // 0x1b8

    // --- ABI v6: system TrueType font --------------------------------------
    // The kernel loads float.ttf/.ttc from the ESP root at boot.  When no
    // face is resident these return 0 / no-op and callers use the bitmap API.
    int  (*ttf_ready)();                                                    // 0x1c0
    int  (*ttf_draw)(u32 cp, i32 x, i32 baseline, i32 px, u32 color);        // 0x1c8
    int  (*ttf_advance)(u32 cp, i32 px);                                     // 0x1d0
    int  (*ttf_line_height)(i32 px);                                         // 0x1d8
    int  (*ttf_text)(const char* utf8, i32 x, i32 baseline, i32 px,          // 0x1e0
                     u32 color, i32 spacing);
    const char* (*ttf_face_name)();                                          // 0x1e8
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

// ABI v5: true when `data` begins with the NVL (library) magic.
bool NvlIsImage(const void* data, usize size);

// ABI v5: set FS.base / TCB for the currently running program from a PT_TLS
// image.  Exposed through NvpApi::set_tls; declared here for completeness.
int  NvpSetTls(const void* tlsImage, u32 fileSize, u32 memSize, u32 align);
