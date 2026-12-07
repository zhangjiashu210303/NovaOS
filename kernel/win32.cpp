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
#include "bootfs.h"
#include "ramfs.h"
#include "idt.h"
#include "gpu.h"
#include "audio.h"
#include "format.h"
#include "serial.h"
#include "tasking.h"
#include "dll.h"
#include "shell.h"

#include <stdarg.h>

#include "win32_core.inc"
#include "win32_mem.inc"
#include "win32_proc.inc"
#include "win32_fs.inc"
#include "win32_lib.inc"
#include "win32_crt.inc"
#include "win32_pycompat.inc"
#include "win32_pyfull.inc"
#include "win32_api.inc"
#include "win32_d2d1.inc"
#include "win32_ui.inc"

// ---------------------------------------------------------------------------
// Self test for the packed Python standard library.  Run `pylib` from the shell
// when the interpreter reports a missing module: every stage importlib depends
// on (archive in the boot set, header, entry index, attribute probe, directory
// listing) is exercised and printed.
// ---------------------------------------------------------------------------
void Win32PylibInfo()
{
    int idx = BootFsIndex("PYTHON.LIB");
    ShellPrint("pylib: boot entry=%d size=%u bytes (bootfs files=%d)\n",
               idx, (u32)BootFsFileSize("PYTHON.LIB"), BootFsCount());
    bool ok = pylib_load();
    ShellPrint("pylib: load=%s buffer=%p size=%u entries=%u\n",
               ok ? "ok" : "FAILED", (void*)g_pyLibData, g_pyLibSize, g_pyEntryCount);
    if (!ok)
        return;

    ShellPrint("pylib: heap used=%u KB of %u KB\n",
               (u32)(HeapUsed() / 1024), (u32)(HeapCapacity() / 1024));

    // Exactly the spelling CPython derives from sys.path (drive colon + caps).
    ShellPrint("pylib: attr C:\\Lib\\encodings = 0x%x (expect 0x10)\n",
               (u32)getattr_impl("C:\\Lib\\encodings"));

    u8* data = nullptr;
    u32 size = 0;
    bool f = pylib_find("C:\\Lib\\encodings\\__init__.py", &data, &size);
    ShellPrint("pylib: find C:\\Lib\\encodings\\__init__.py = %d (%u bytes)\n",
               (int)f, size);

    // Exactly what importlib does for one sys.path entry.
    int total = 0, dirs = 0;
    char sample[3][48];
    memset(sample, 0, sizeof(sample));
    void* h = find_first("C:\\Lib\\*");
    if (h != H_INVALID) {
        FindObj* fo = find_at(h);
        int i;
        while (fo && find_next_match(fo, &i)) {
            if (total < 3)
                strncpy(sample[total], fo->names[i], 47);
            if (fo->dirs[i])
                ++dirs;
            ++total;
        }
        w_FindClose(h);
    }
    ShellPrint("pylib: list C:\\Lib -> %d entries (%d dirs) [%s|%s|%s]\n",
               total, dirs, sample[0], sample[1], sample[2]);
}
