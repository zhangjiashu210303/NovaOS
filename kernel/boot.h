#pragma once

#include "types.h"

// System boot chain: EFI -> startsystem.nvp -> NovaOS.
//
// The startup package is an NVP whose manifest carries a `boot` object:
//   { "label":"NovaOS 64", "modules":["NOVASYS.DLL", ...], "shell":true }
// The kernel reads that manifest after the framebuffer and file systems are
// ready, loads the listed NOVAOS-class driver DLLs and hands control to the
// shell.  The PE payload is kept as a reserved launcher image; the boot path
// consumes the manifest directly so the core bootstrap stays statically
// linked (paging/heap/loader must exist before any DLL can be mapped).
//
// Returns true when the package was parsed and its modules were loaded.
bool BootSystemFromNvp(const char* path = "startsystem.nvp");
