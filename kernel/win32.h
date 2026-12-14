#pragma once

#include "types.h"

// Resolve a Win32 (or CRT) import by name.  Returns 0 when unknown.
u64 Win32Resolve(const char* name);

// Called by the PE loader before invoking an image.
void Win32BeginRun(const char* exeName, void* imageBase, const char* args = nullptr);

// Diagnostics: dump the state of the packed Python standard library, and trace
// the next N filesystem answers the shim gives (0 disables).
void Win32PylibInfo();
void Win32FsTraceEnable(int lines);

// The loader supplies the shell output and non-local-exit hooks.
void Win32SetHooks(void (*writeN)(const char*, usize), void (*exitFn)(int));
