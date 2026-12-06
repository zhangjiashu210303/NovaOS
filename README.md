# NovaOS

A 64-bit hobby operating system: NASM + MSVC + QEMU, UEFI-booted, with a
native graphical desktop, window manager, Wi-Fi support, Rust SDK, and a
browser engine.

## Features

- UEFI (GOP) boot into long mode, own GDT/IDT/paging, 64 MiB kernel heap.
- Native GPU drivers (Bochs/QEMU stdvga, virtio-gpu 2D, generic LFB, GOP).
- Window manager: draggable/resizable rounded windows, dark title bars with
  minimize/maximize/close, centred taskbar and a tray with live clock.
- Forest wallpaper embedded as RGB565 and scaled to any supported resolution.
- Wi-Fi subsystem: PCI detection of Intel/Realtek/Atheros controllers (incl.
  AX211), software scan/association state, `wifi` shell commands and a GUI
  settings window. QEMU runs in demo mode when no wireless card is present.
- Native application SDK: `nova_window_*` drawing API plus a Rust `no_std`
  demo (`RUSTWEI.EXE`) that creates and draws a window.
- Browser engine skeleton with HTML/CSS subset roadmap.
- Adaptive 8x16 / 16x32 native bitmap fonts for crisp text at 1024x768,
  1366x768 and 4K; 8-pixel width alignment avoids 1366-mode corruption.
- PE32+ loader with relocations, Win32/CRT shim, NTFS read-only.

## Build

```bat
build.bat
```

Programs: `programs\build.bat`, `programs\build_rust.bat`.

## Run

```powershell
powershell -ExecutionPolicy Bypass -File tools\qemu-local.ps1 -Wait 25
```

## Write to USB

```powershell
powershell -ExecutionPolicy Bypass -File tools\update-usb.ps1
```
