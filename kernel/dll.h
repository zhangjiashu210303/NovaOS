#pragma once

#include "types.h"

// PE32+ DLL loader.
//
// DLLs are mapped from the same read-only file systems as EXEs (NTFS root or
// the boot-ESP preload), relocated, linked against the exports of already
// loaded DLLs and the built-in Win32/NovaOS shim, then attached by calling
// their DllMain(DLL_PROCESS_ATTACH).  The registry also owns the main EXE so
// GetModuleHandle(NULL) and GetProcAddress() behave like Windows.

// Load a module by name.  Accepts a bare name ("TESTDLL.DLL"), a name without
// an extension ("TESTDLL") or a path; known system DLLs resolve to a pseudo
// handle whose functions come from the Win32 shim.  Returns nullptr on error.
void* DllLoad(const char* name);

// Resolve an export for a module handle returned by DllLoad (or the pseudo
// system handle).  Returns nullptr when the symbol does not exist.
void* DllGetProc(void* base, const char* name);

// Release a reference.  When the last reference goes away the DLL receives
// DllMain(DLL_PROCESS_DETACH), its implicit imports are released and the
// registry entry is retired.  The mapped pages themselves stay reserved for
// the session; a later DllLoad maps a fresh copy.
bool DllFree(void* base);

// Mark a module as not wanting DLL_THREAD_ATTACH/DETACH notifications.  NovaOS
// does not deliver thread notifications yet, so this only records intent.
void DllDisableThreadCalls(void* base);

// Find an already loaded module (or the pseudo system handle).
void* DllGetModule(const char* name);

// Base file name of a loaded module, or nullptr when the handle is unknown.
const char* DllModuleName(void* base);

// Module whose mapped image contains `addr` (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS).
void* DllFromAddress(const void* addr);

// Per-program lifecycle.  DllProcessBegin() starts a fresh module reference
// set; DllProcessEnd() detaches and retires every DLL loaded while the
// program ran, in reverse load order (dependents before dependencies).
void DllProcessBegin();
void DllProcessEnd();

// Register the currently running EXE as the main module.
void DllSetMain(const char* exeName, void* base, u32 size);

// Resolve `func` from `module`; checks loaded DLL export tables first, then
// the native NovaOS API and the Win32 shim.  Used by both PE import loops.
u64 DllResolveExport(const char* module, const char* func);

// True for DLL names that are implemented by the kernel shim rather than by a
// real file on disk.
bool DllIsSystemName(const char* name);
