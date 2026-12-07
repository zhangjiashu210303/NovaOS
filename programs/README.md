# NovaOS user programs

This folder contains sample programs that the NovaOS shell can run:
freestanding native PE images, minimal Win32 images, and full static-CRT
console apps.

## Batch scripts (`.CMD` / `.BAT`)

The shell has a small built-in batch interpreter. Supported syntax:

- `@echo off` / `echo on`
- `echo <text>` including `%0`..`%9`, `%*`, `%%`
- `rem ...` and `:: ...` comments
- `:label` and `goto label`
- `exit` / `exit /b`
- blank lines, and any normal shell command (`ls`, `cat`, `time`, `run ...`)

Run a script with either form:

```
cmd DEMO.CMD
run DEMO.CMD
cmd ARGS.CMD alpha beta
```

`DEMO.CMD` runs the PE sample and a few shell commands. `ARGS.CMD` shows
argument expansion, `goto` and `exit /b`.

## PE32+ programs (`.EXE`)

`run HELLO.EXE` loads an x86-64 PE32+ image from the NTFS root into the kernel
heap, applies base relocations, resolves imports by name, and calls the entry
point synchronously. The same loader can run freestanding samples, minimal
Win32 programs, and full static-CRT console apps (see below).

The ABI is the normal Microsoft x64 calling convention. For the native sample
the entry point is just a normal function with no arguments (it exports
`nova_start`).

`novaos_api.h` declares the imported functions:

| Function | Purpose |
| --- | --- |
| `nova_print(const char*)` | write a string |
| `nova_print_int(long long)` | write an integer |
| `nova_ticks()` | timer ticks since boot |
| `nova_alloc(size)` | bump-allocate kernel heap |
| `nova_width()` / `nova_height()` | framebuffer size |
| `nova_beep(hz)` | play a short tone |
| `nova_exit(code)` | return to the shell |

Imports are matched by name against a single kernel table. Unknown names fail
the load with `run: unresolved import '...' (from ...)`.

### Build

```
build.bat
```

Requires Visual Studio (x64). It produces:

- `build\HELLO.EXE` — freestanding, imports the native `NOVAOS.DLL` API
- `build\WINAPI.EXE` — a genuine Win32 PE importing `KERNEL32.dll` and
  `USER32.dll` by name

Both are linked with `/NODEFAULTLIB /FIXED:NO`, so they can be loaded at any
base. `WINAPI.EXE` has no absolute relocations at all; the loader detects
that and treats it as position-independent.

`build_real.bat` additionally builds `build\REALAPP.EXE` as a normal MSVC C++
console program with the **static** CRT (`/MT`) and STL. It is not
freestanding: it goes through the real CRT startup and uses iostream,
`std::string`, `std::vector`, `std::sort`, `new`/`delete`, `malloc`/`free`,
`printf`/`snprintf`, `GetTickCount64`, `Sleep` and `MessageBoxA`.

### Add to the test disk

After building, inject the files into the NTFS test image:

```
python ..\tools\ntfs_add.py ..\disk\ntfs.img HELLO.EXE=build\HELLO.EXE WINAPI.EXE=build\WINAPI.EXE REALAPP.EXE=build\REALAPP.EXE DEMO.CMD=demo.cmd ARGS.CMD=args.cmd
```

The injector allocates clusters via `$Bitmap` and writes non-resident
`$DATA` attributes, so images larger than one MFT record also work. Existing
names are skipped by default; pass `--replace` to rewrite an existing file
(reusing its MFT record and recycling its clusters).

## Win32 compatibility (static CRT + PE32+ DLLs, not a full Windows subsystem)

NovaOS is not a full Windows subsystem: there is no PEB/TEB setup, no window
manager and no real exception unwinding. Apps that need a GUI or real
`ucrtbase.dll` code will not work; `cmd.exe`, `notepad.exe`, etc. are not
supported.

What **does** run is a console program built with the **static CRT** (`/MT`)
and linked only to `kernel32.lib` / `user32.lib`. The loader resolves every
import by name against a built-in shim table, so the static CRT startup, heap,
stdio, iostream/STL and locale fallback work.

A PE32+ DLL loader is implemented as well: `LoadLibraryA/W`,
`LoadLibraryExA/W`, `GetProcAddress`, `FreeLibrary`, `GetModuleHandleA/W/Ex*`
and `DisableThreadLibraryCalls` work for real DLL files. The loader maps and
relocates the image, resolves its imports (recursively loading dependencies),
calls `DllMain(DLL_PROCESS_ATTACH)`, tracks references, and calls
`DllMain(DLL_PROCESS_DETACH)` when the last reference goes away or the program
exits (reverse load order). Known system names (`kernel32`, `user32`,
`ucrtbase`, `api-ms-win-*`, ...) resolve to the Win32 shim instead of a file.
DLL images remain mapped for the session; a later load maps a fresh copy.

`REALAPP.EXE` is a normal `cl /MT` C++ program that prints its results and
returns 0. `WINAPI.EXE` is the smaller dynamic-import demo, `HELLO.EXE` uses the
native `novaos_api.h` API, and `DLLTEST.EXE` + `TESTDLL.DLL` exercise both the
linker import table and explicit `LoadLibrary`/`GetProcAddress`/`FreeLibrary`.

Supported Win32 surface (matched by name, DLL name ignored):

- **Console**: `GetStdHandle`, `SetStdHandle`, `WriteConsoleA/W`, `WriteFile`,
  `ReadFile`, `ReadConsoleW`, `GetFileType`, `GetConsoleMode`,
  `GetConsoleOutputCP`, `FlushFileBuffers`, `CloseHandle`
- **Process/module**: `ExitProcess`, `TerminateProcess`, `GetCurrentProcess`,
  `GetCurrentProcessId`, `GetCurrentThreadId`, `GetModuleHandleA/W`,
  `GetModuleHandleExA/W`, `GetModuleFileNameA/W/ExA/ExW`, `GetProcAddress`,
  `LoadLibraryA/W`, `LoadLibraryExA/W`, `FreeLibrary`,
  `DisableThreadLibraryCalls`, `GetCommandLineA/W`, `GetStartupInfoA/W`,
  `GetLastError`, `SetLastError`
- **Timing**: `GetTickCount(64)`, `QueryPerformanceCounter`,
  `GetSystemTimeAsFileTime`, `Sleep` (cooperative)
- **Heap**: `GetProcessHeap`, `HeapAlloc`, `HeapFree`, `HeapSize`,
  `HeapReAlloc` (bump allocator; frees are no-ops)
- **Thread/Fiber local storage**: `FlsAlloc`, `FlsFree`, `FlsGetValue`,
  `FlsSetValue`; critical sections are no-ops
- **String/code page**: `GetACP`, `GetOEMCP`, `IsValidCodePage`,
  `GetCPInfo`, `MultiByteToWideChar`, `WideCharToMultiByte`,
  `CompareStringW`, `LCMapStringW`, `LCMapStringEx`, `GetStringTypeW`,
  `GetUserDefaultLCID`, `IsValidLocale`, `GetLocaleInfoW`,
  `EnumSystemLocalesW`
- **Environment**: `GetEnvironmentStringsW`, `FreeEnvironmentStringsW`,
  `SetEnvironmentVariableW`
- **Exception stubs**: `RaiseException`, `UnhandledExceptionFilter`,
  `SetUnhandledExceptionFilter`, `RtlCaptureContext`,
  `RtlLookupFunctionEntry`, `RtlVirtualUnwind`, `RtlUnwind(Ex)`,
  `RtlPcToFileHeader`, `EncodePointer`, `DecodePointer`
- **Misc**: `IsDebuggerPresent`, `IsProcessorFeaturePresent`,
  `VirtualProtect`, `InitializeSListHead`
- **USER32**: `MessageBoxA` (text fallback printed to the shell; no dialog)
- **File APIs** exist but always fail (`CreateFileW`, `FindFirstFileExW`, ...)

Not supported: C++ exceptions (SEH/unwinding is stubbed), TLS-based runtime
features, threads created by the program, real windows/messages, and real
`ucrtbase.dll`/`vcruntime140.dll` code. Programs run synchronously on the shell
task; EXE images and heaps are not reclaimed after exit, and DLL code pages stay
reserved for the session, though DLL registry entries are retired on
`FreeLibrary`/process exit.

The native samples (`novaos_api.h`) remain freestanding: they only get the
functions in that header, with no `malloc`, `printf`, TLS or SEH.

## Rust programs (`rustwei`)

`programs/rustwei` is a `#![no_std]` Rust crate built as a `staticlib` for
`x86_64-pc-windows-msvc`.  It calls the same `nova_*` ABI, so the kernel PE
loader runs it just like a C/C++ program.

```bat
cd programs
build_rust.bat          rem -> build\RUSTWEI.EXE
```

The C ABI is in `programs/novaos_rust.h`; the Rust bindings and a minimal
`memcpy`/`memset`/panic runtime are in `programs/rustwei/src/lib.rs`.  Link the
staticlib with `/ENTRY:nova_start /NODEFAULTLIB` against `build\novaos.lib`.

On the ESP, `RUSTWEI.EXE` is copied and listed in `PROGRAMS.LST` by
`tools\update-usb.ps1`, so `run RUSTWEI.EXE` works from USB boot too.

## Native GPU driver and `GPU.CFG`

NovaOS programs the display itself over PCI; it does not use the firmware's
VBE/VESA/GOP mode for the final desktop. At boot the kernel:

1. reads `GPU.CFG` from NTFS, or from the boot ESP preload when no NTFS
   volume is reachable (real hardware);
2. scans PCI for a supported display controller;
3. programs the mode and uses that device's linear framebuffer (or a
   driver-owned surface).

Supported backends (selected with `driver=`):

| `driver=` | Backend |
| --- | --- |
| `auto` | try `stdvga`/`bochs`, then `virtio`; else keep GOP |
| `stdvga`, `bochs`, `qemu` | Bochs/QEMU stdvga via DISPI (`1234:1111`) |
| `virtio`, `virtio-gpu` | modern virtio-pci virtio-gpu 2D scanout (`1AF4:1050`) |
| `lfb` | generic PCI display BAR0, or the explicit `fb=` address |
| `gop` / `firmware` / `none` | keep the firmware GOP framebuffer |

`GPU.CFG` format (comments start with `#` or `;`):

```
driver=auto
width=1920
height=1080
bpp=32

# optional: force a framebuffer instead of probing a PCI BAR
# fb=0x80000000
# pitch=7680
```

Defaults are 1920x1080x32. Common modes 1920x1080, 2560x1440 and 3840x2160
are all supported. The UI is laid out at 1920x1080 and scaled by the kernel
when the real mode is larger, so text stays sharp and readable at 2K/4K.

If no supported device is found the kernel keeps the firmware framebuffer as a
fallback; if there is none either, boot stops.

The shell `gpu` command reports the active driver, mode, pitch and framebuffer
address. Real Intel/AMD/NVIDIA cards are not supported beyond the generic LFB
fallback, because their mode-setting requires vendor-specific firmware/specs.

## Booting from a USB stick (no NTFS)

On real hardware the kernel has no USB mass-storage or exFAT driver, so the
NTFS test image is not available. To keep programs usable, the UEFI loader
reads files off the boot ESP (`\NOVAOS`) into RAM before `ExitBootServices`:

* `GPU.CFG`
* the programs listed in `\NOVAOS\PROGRAMS.LST` (`.EXE`, `.CMD`, `.BAT`)

The unified file-system layer then serves `ls`, `cat` and `run` from NTFS when
present, otherwise from this boot-ESP preload. `tools\update-usb.ps1` copies
the built programs, `disk\GPU.CFG`, and regenerates `PROGRAMS.LST` on the ESP
labelled `NOVAOS` (run it elevated).


