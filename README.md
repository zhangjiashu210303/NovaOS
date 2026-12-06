# NovaOS

A small 64-bit hobby operating system: NASM + MSVC + QEMU, UEFI-booted, with a
native graphical desktop, a PE32+ program loader, a growing Win32/CRT
compatibility layer, and support for freestanding Rust programs.

## Features

- UEFI (GOP) boot into long mode, own GDT/IDT/paging, 64 MiB kernel heap.
- Native GPU driver (no VBE/VESA): Bochs/QEMU **stdvga** (DISPI), **virtio-gpu**
  2D, generic PCI LFB, with a GOP fallback.
- `GPU.CFG` selects `driver=`, `width=`, `height=`, `bpp=` and an optional
  forced `mode=` (GOP index) from NTFS or the boot ESP.  The firmware mode list
  is probed by actually calling `SetMode` (some firmware hides the native mode
  from `QueryMode`); the chosen/best mode is written to `\NOVAOS\MODES.TXT`.
- Adaptive UI: large panels render at a 1920x1080 logical surface and scale up,
  while panels below 1440 px wide switch to a compact 8x16 font and tighter
  layout (so 1024x768 is readable instead of oversized).
- Smooth pointer: static chrome is cached in a background buffer, and a mouse
  move only restores the cursor underlay and blits the small dirty rectangle.
- PS/2 mouse with a Windows-style arrow cursor, keyboard, AC'97 audio,
  multitasking, NTFS read-only.
- ACPI power management: `poweroff` walks RSDP -> RSDT/XSDT -> FADT, parses
  `_S5_` from the DSDT and performs the real S5 transition (QEMU ports are a
  fallback).  The status bar and `sysinfo` report total physical RAM from the
  UEFI memory map, separate from the 64 MiB kernel heap.
- Built-in **nova browser** view (local page skeleton with scrolling), the
  starting point for the HTML/CSS subset and network stack.
- PE32+ loader with base relocations, by-name import resolution, and the
  `nova_*` native API (`nova_print`, `nova_alloc`, `nova_exit`, ...).
- Win32/CRT shim so static-CRT (`/MT`) MSVC programs run.
- USB boot: the ESP is preloaded (`\NOVAOS`) so `ls`/`cat`/`run` work on real
  hardware without an NTFS volume.
- **rustwei**: a freestanding Rust (`no_std`) program linked to the NovaOS
  native ABI and run by the PE loader.
- **Writable RAM drive** (`ramfs`): real create/delete/rename/read/write in the
  file manager's `Nova 盘 (N:)` view.  Documents and images saved by the apps
  live here for the session.  `ramfs` shell command lists its contents.
- **Interactive Rust apps**: the SDK supports `nova_app_callbacks` (draw/key/
  mouse), so a Rust PE can register callbacks and stay live.  Two apps ship:
  - **NovaOffice** (`OFFICE.EXE`, shell `office`): word processor.  Its document
    model and editing engine are a `no_std` port of the open-source
    [rust-office](https://github.com/rsasaki0109/rust-office) `office-core`
    crate (MIT OR Apache-2.0; see `programs/apps/office-core/ATTRIBUTION.md`):
    paragraphs/runs/styles, caret + selection, undo/redo, bold/italic/underline,
    lists, word/char counts, save/open to the RAM drive.
  - **NovaPaint** (`PAINT.EXE`, shell `paint`): raster editor with pen, eraser,
    line, rect, circle, flood fill, palette, undo and image save/open.
- Start menu pins for both apps; double-clicking a `.TXT`/`.PIC` file in
  Explorer opens it in the matching app.

## Layout

| Path | Contents |
| --- | --- |
| `kernel/` | Kernel sources (C++/NASM) |
| `programs/` | User programs, native API header, Rust crate |
| `tools/` | QEMU test scripts, USB writer, NTFS image tools |
| `disk/GPU.CFG` | Default GPU configuration |
| `build.bat` | Builds `esp/EFI/BOOT/BOOTX64.EFI` |

## Build

```bat
build.bat
```

Produces `esp\EFI\BOOT\BOOTX64.EFI`.

User programs:

```bat
cd programs
build.bat          rem HELLO.EXE, WINAPI.EXE
build_real.bat     rem REALAPP.EXE (static CRT)
build_rust.bat     rem RUSTWEI.EXE (requires Rust + MSVC)
```

All three Rust apps (plus the open-source office engine) build in one step:

```powershell
powershell -ExecutionPolicy Bypass -File tools\build-apps.ps1
rem -> RUSTWEI.EXE, OFFICE.EXE, PAINT.EXE in programs\build\
```
Then copy the EXEs into `esp\NOVAOS\` before writing the USB (or run
`tools\update-usb.ps1`, which deploys `programs\build\*.EXE`).

## Run in QEMU

```bat
powershell -ExecutionPolicy Bypass -File tools\qemu-test.ps1 -Wait 30
```

## Write a bootable USB

Create the layout once (1 GiB FAT32 ESP labelled `NOVAOS` + exFAT data labelled
`NOVA-DATA`), then update it elevated:

```powershell
powershell -ExecutionPolicy Bypass -File tools\update-usb.ps1
```

## Rust support

`programs/rustwei` is a `#![no_std]` staticlib for `x86_64-pc-windows-msvc`.
`programs/build_rust.bat` builds it and links `RUSTWEI.EXE` against
`programs/novaos.def`.  The C ABI is documented in `programs/novaos_rust.h`.

## Status / limits

- Real Intel/AMD/NVIDIA mode-setting is not implemented; only the generic LFB
  and GOP fallback are available on such hardware.
- NTFS is read-only; the exFAT data partition and USB mass storage are not yet
  readable by the kernel (programs boot from the ESP preload).
- The Win32 layer covers static-CRT console programs, not real windows/SEH.
