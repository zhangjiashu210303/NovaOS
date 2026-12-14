#pragma once

#include "types.h"

// A real x86-64 TEB / PEB for PE programs running on NovaOS.
//
// Everything runs in ring 0, so there is no swapgs and no separate kernel GS
// area: IA32_GS_BASE always points at the current task's TEB.  The offsets
// match the Windows x64 layout used by the MSVC CRT and Rust's std, which is
// what makes __declspec(thread), TlsAlloc and the UCRT's per-thread data work.

struct Teb {
    u8 raw[0x2000];
};

namespace TebOff {
    const u32 ExceptionList        = 0x00;
    const u32 StackBase            = 0x08;
    const u32 StackLimit           = 0x10;
    const u32 FiberData            = 0x20;
    const u32 Self                 = 0x30;
    const u32 EnvironmentPointer   = 0x38;
    const u32 ClientId             = 0x40;   // u64 process, u64 thread
    const u32 TlsPointer           = 0x58;   // u64* (loader TLS blocks)
    const u32 Peb                  = 0x60;
    const u32 LastError            = 0x68;
    const u32 CurrentLocale        = 0x108;
    const u32 DeallocationStack    = 0x1478;
    const u32 TlsSlots             = 0x1480; // 64 x u64 (TlsAlloc/Fls)
    const u32 TlsExpansionSlots    = 0x1780;
    const u32 FlsSlots             = 0x17F0;
}

namespace PebOff {
    const u32 ImageBaseAddress     = 0x10;
    const u32 Ldr                  = 0x18;
    const u32 ProcessParameters    = 0x20;
    const u32 ProcessHeap          = 0x30;
    const u32 OSMajorVersion       = 0xA4;
    const u32 OSMinorVersion       = 0xA8;
    const u32 OSBuildNumber        = 0xAC;
    const u32 OSPlatformId         = 0xB0;
}

// RTL_USER_PROCESS_PARAMETERS (x64).  UNICODE_STRINGs occupy 16 bytes each:
// u16 Length, u16 MaximumLength, u64 Buffer.
namespace ProcParamOff {
    const u32 MaximumLength        = 0x000;
    const u32 Length               = 0x004;
    const u32 Flags                = 0x008;
    const u32 ConsoleHandle        = 0x010;
    const u32 ConsoleFlags         = 0x018;
    const u32 StandardInput        = 0x020;
    const u32 StandardOutput       = 0x028;
    const u32 StandardError        = 0x030;
    const u32 CurrentDirectory     = 0x038; // CURDIR: UNICODE_STRING + HANDLE
    const u32 DllPath              = 0x050;
    const u32 ImagePathName        = 0x060;
    const u32 CommandLine          = 0x070;
    const u32 Environment          = 0x080;
}

// Boot-time setup: creates the PEB and the main thread's TEB and loads GS.
void TebInitSystem(u64 currentRsp);

// Record the real firmware stack region so the main TEB reports honest bounds
// to GetCurrentThreadStackLimits().  Must be called before TebInitSystem().
void TebSetDefaultStackBounds(u64 low, u64 high);
// Update the *current* thread's reported stack region (used after the kernel
// moves itself onto a larger hand-allocated stack).
void TebSetCurrentStackBounds(u64 low, u64 high);

// Create (but do not activate) a TEB for a new task stack.  Loader TLS blocks
// are allocated; TLS callbacks receive DLL_THREAD_ATTACH from the task itself
// once its GS base is active (TebThreadAttach).
Teb* TebCreate(u64 stackBase, u64 stackTop, u32 threadId);

// Make `teb` the active GS base (IA32_GS_BASE and KERNEL_GS_BASE).
void TebActivate(Teb* teb);

// TEB of the calling task (read back through IA32_GS_BASE).
Teb* TebCurrent();

// Per-thread LastErrorValue and thread id.
u32  TebGetLastError();
void TebSetLastError(u32 value);
u32  TebThreadId(const Teb* teb);

// Run the registered TLS callbacks with DLL_THREAD_ATTACH / DETACH.
void TebThreadAttach(Teb* teb);
void TebThreadDetach(Teb* teb);

// Classic process-global TlsAlloc/Fls slot namespace.  Slot values live in the
// TEB, so they are naturally per thread.
u32  TlsSlotAlloc();
bool TlsSlotFree(u32 index);
void* TlsSlotGet(Teb* teb, u32 index);
bool  TlsSlotSet(Teb* teb, u32 index, void* value);
void  TlsSlotClearThread(Teb* teb);

// Loader TLS (the ThreadLocalStoragePointer array used by __declspec(thread)).
void* NativeTlsGet(Teb* teb, u32 index);
bool  NativeTlsSet(Teb* teb, u32 index, void* value);

// PEB accessors.
void* PebImageBase();
void  PebSetImageBase(void* base);
void  PebSetCommandLine(const char* name);
void  PebSetProcessInfo(const char* imagePath, const char* commandLine);
void  PebSetStandardHandles(void* in, void* out, void* err);
u16*  PebEnvironmentBuffer();
u32   PebEnvironmentCapacity();
void  PebSetEnvironment(const u16* block, u32 words);
const u16* PebCommandLine();

// Register the TLS directory of a freshly mapped EXE/DLL.  All addresses are
// RVAs into `imageBase`.  Assigns the module's TLS index, allocates a block for
// every existing thread and invokes its TLS callbacks for DLL_PROCESS_ATTACH.
// Drop every image's loader-TLS entry and the per-thread pointers, so the next
// image registered starts at index 0 again.
void TlsResetImages();

void TlsRegisterImage(void* imageBase, usize imageSize,
                      u64 rawStartRva, u64 rawEndRva,
                      u64 indexRva, u64 callbacksRva,
                      u32 zeroFill);
