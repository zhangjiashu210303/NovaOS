// Broad Win32 / CRT compatibility layer for PE programs.
//
// This is not a Windows subsystem: there is no DLL loader, no PEB/TEB, no
// window manager and no real SEH.  It implements the entry points that normal
// console programs (static CRT) and many Win32 console apps import, with real
// behaviour for console, heap, strings, time, read-only files, threads and
// synchronization.  GUI, GDI and registry entry points exist as safe shims so
// images load and run without trapping on missing imports.
//
// The implementation is split into *.inc chunks to keep each source file a
// manageable size; they are all part of this single translation unit.

#include "win32.h"
#include "heap.h"
#include "ntfs.h"
#include "idt.h"
#include "gpu.h"
#include "audio.h"
#include "format.h"
#include "serial.h"
#include "tasking.h"

#include <stdarg.h>

#include "win32_core.inc"
#include "win32_mem.inc"
#include "win32_proc.inc"
#include "win32_fs.inc"
#include "win32_lib.inc"
#include "win32_api.inc"
#include "win32_d2d1.inc"
#include "win32_ui.inc"
