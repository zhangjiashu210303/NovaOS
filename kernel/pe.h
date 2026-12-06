#pragma once

#include "types.h"

// Load a PE32+ (x86-64) image from the NTFS root and execute it.  The program
// runs synchronously on the caller's stack; it may call the small NovaOS API
// (nova_print, nova_exit, ...) exported by the loader.
// Returns 0 on success, negative on a loader error.
int PeRunFile(const char* path);
