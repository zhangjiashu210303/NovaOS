#pragma once

#include "types.h"

// Load a PE32+ (x86-64) image from the NTFS root and execute it.  The program
// runs synchronously on the caller's stack; it may call the small NovaOS API
// (nova_print, nova_exit, ...) exported by the loader.
// Returns 0 on success, negative on a loader error.
int PeRunFile(const char* path);
// Same loader, but the image is already in memory (NVP packages, DLL payloads).
int PeRunImage(const u8* file, usize got, const char* path);
// Set the launch argument visible to a PE via nova_get_arg().  Used by the
// file manager to open a document in the matching application.
void PeSetArg(const char* s);
// Launch argument currently visible to a PE (used to build the command line).
const char* PeGetArg();
// Resolve a symbol against the native NovaOS API and the Win32/CRT shim.
// Used by the DLL loader when an import is not served by a loaded module.
u64 PeResolveNative(const char* name);
// Last PE image loaded (base, size), for the exception handler's stack scan.
extern u64 g_peImageBase;
extern u64 g_peImageSize;
