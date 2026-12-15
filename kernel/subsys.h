#pragma once

#include "types.h"

// Subsystem DLL manager: UI.DLL, GL.DLL and VK.DLL are independent PE32+
// NOVAOS-class modules built from the original kernel subsystem sources.
// The kernel loads them after GPU/WM/file systems are ready, injects a NovaApi
// table of real kernel function addresses, and exposes their exports to PE
// programs through the native API resolver.
//
// The desktop itself keeps using the statically linked Lume rendering path so
// its pixels are byte-for-byte unchanged; the DLLs provide the exact same code
// for third-party programs and for the PR / crash-attribution framework.

bool SubsysInit();                       // load + inject all three DLLs
void* SubsysHandle(const char* name);    // "UI"/"GL"/"VK" -> module handle
void* SubsysProc(const char* name, const char* func);  // resolved export
bool SubsysReady();
int  SubsysLoadedCount();
void SubsysInfo(char* out, usize cap);
