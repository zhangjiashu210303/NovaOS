#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// NOVAOS kernel module model.
//
// Every kernel-side component is represented as a module.  Two kinds exist:
//
//   * CORE  — statically linked into BOOTX64.EFI (paging, heap, IDT, GPU,
//             scheduler, ...).  These must be resident before any PE loader
//             can run: the loader itself needs paging, heap and the file
//             system, so a pure-DLL kernel has an unavoidable chicken-and-egg
//             bootstrap.  CORE modules are registered for diagnostics only.
//   * DLL   — a PE32+ image that exports the NOVAOS module ABI and is mapped
//             by the same loader used for application DLLs.  Hardware/file
//             system drivers are meant to live here.
//
// A NOVAOS-class DLL exports at least:
//     int  nova_mod_init(void* ctx);      // 0 = success
//     void nova_mod_info(char* buf, u32 cap);   // optional
// and may export DllMain as its PE entry point.  The module registry records
// each mapped image's base/size so the exception handler can attribute a
// faulting RIP to a module (see panic.cpp).
// ---------------------------------------------------------------------------

#define NVA_MOD_MAX   32
#define NVA_MOD_NAME  48
#define NVA_MOD_PATH  76

enum NvaModKind {
    NVA_MOD_CORE = 0,
    NVA_MOD_DLL  = 1,
};

struct NvaModule {
    char name[NVA_MOD_NAME];
    char path[NVA_MOD_PATH];
    u64  base;          // mapped image base (0 for CORE)
    u32  size;          // SizeOfImage (0 for CORE)
    u8   kind;
    bool loaded;
    bool healthy;
    u32  faults;
    u64  initProc;      // nova_mod_init export
    u64  infoProc;      // nova_mod_info export (0 when absent)
};

// Initialize the registry (safe to call more than once).
void NvaModInit();

// Register a statically linked component (diagnostics only).
int NvaModRegisterCore(const char* name, u64 base = 0, u32 size = 0);

// Load a PE32+ NOVAOS-class DLL from `path`, call nova_mod_init and register
// it.  Negative return values are loader errors; on failure no entry is
// added (unless init itself failed, in which case a faulty entry is kept).
int NvaModLoadDll(const char* path, const char* name = nullptr);

// Attribute an address to a loaded module (used by the crash handler).
NvaModule* NvaModFindAddr(u64 addr);
NvaModule* NvaModFindName(const char* name);

int        NvaModCount();
NvaModule* NvaModAt(int index);
void       NvaModFault(NvaModule* m);
void       NvaModList(char* out, usize cap);
const char* NvaModKindName(u8 kind);
