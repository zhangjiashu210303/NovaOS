# NovaOS

A small 64-bit hobby operating system: NASM + MSVC + QEMU, UEFI-booted, with a
native graphical desktop, a PE32+ program loader, a growing Win32/CRT
compatibility layer, and support for freestanding Rust programs.

## Features

- **Liquid Glass UI**: a unified glassmorphism design system (`kernel/glass.h`)
  applied across the desktop.  `GpuBlurRect` performs a separably-computed
  sliding-window backdrop blur directly on the framebuffer (O(pixels),
  radius-independent); glass layers then combine a translucent tint (54% fill,
  22px blur), a 1px low-contrast hairline and a subtle specular top highlight.
  Taskbar, Start menu, window chrome, Settings, Explorer and the power flyout
  share one material spec.  The taskbar uses a capsule navigation that eases
  open on hover/active with a natural easing curve so neighbours reflow
  smoothly; the wallpaper uses a low-saturation diffuse wash so colour bleeds
  through the glass while text stays readable.  Solid primary buttons stay
  opaque for contrast.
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
- PE32+ DLL loader: `LoadLibraryA/W`, `LoadLibraryExA/W`, `GetProcAddress`,
  `FreeLibrary`, `GetModuleHandle*` and `DisableThreadLibraryCalls`, with base
  relocations, export/import resolution, `DllMain(DLL_PROCESS_ATTACH/DETACH)`
  and dependency reference counting.  Known system DLL names resolve to the
  built-in Win32 shim; images stay mapped for the session and a later load maps
  a fresh copy.
- **NOVAOS startup chain**: `EFI -> startsystem.nvp -> NovaOS`.  A boot-ESP NVP
  manifest carries the system label and a `boot.modules` list; after the
  framebuffer and file systems come up the kernel parses it, maps each listed
  PE32+ module and only then hands control to the shell.  A minimal static core
  (paging, heap, IDT, loader, file systems) must stay resident because the
  loader itself needs it to bootstrap.
- **NOVAOS-class kernel modules / DLLs**: the registry in `kernel/mod.cpp`
  tracks every core component and loaded DLL with base/size/health/fault
  counters.  `NOVASYS.DLL` is a freestanding PE32+ module built by
  `tools/build-modules.sh`; the `mod` shell command lists the registry and
  faulting RIPs are attributed to their module for diagnostics.
- **Subsystem DLLs**: UI, GL (software OpenGL) and Vulkan are each built as an
  independent PE32+ NOVAOS-class DLL (`UI.DLL`, `GL.DLL`, `VK.DLL`) from their
  original kernel sources — byte-identical rendering code.  The kernel loads
  them at boot via `SubsysInit()`, injects a `NovaApi` table of real kernel
  function addresses, and the `subsys` command lists them.  The static Lume
  desktop path stays intact, so the UI is pixel-for-pixel unchanged; PE
  programs resolve `gl*`/`vk*` through the DLL exports.
- **Lume desktop**: the shell reproduces the Lume Desktop showcase layout — a
  left column of liquid-glass widgets (month calendar, weather + hourly strip,
  live CPU/memory/GPU rings, almanac, to-do and a large violet clock), a
  top-centre Dynamic Island (clock / media / Wi-Fi / battery), a bottom centred
  pill Dock of coloured squircle app glyphs, and the blue misty-forest
  wallpaper.  The widget column and island are fed by real kernel data
  (`SystemClockNow`, `HeapUsed`, `TaskCount`, `TimerTicks`).  `launchpad` (or the
  Dock's first tile) opens a full-screen frosted app grid built from the boot
  set — click a tile to launch it, Esc to close.  All icons are original SVG
  artwork generated at build time (`tools/genicons.py`); Lume's own name,
  logos and icon assets are not reused.
- **Crash containment**: a fault inside a PE program or a NOVAOS-class DLL is
  recovered by rewriting the ISR's iretq frame to a clean shell stack and
  returning to `nova>` (the crashed frames are discarded) — `crash app` tests
  this.  A fault in statically linked core code paints a classic blue screen
  with STOP code, RIP/CR2, registers and a module-tagged stack; `crash kernel`
  tests it.  The second fault during recovery is always fatal (no infinite
  restart loop).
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

Kernel module DLL and startup package (Linux cross toolchain):

```bash
tools/build-modules.sh          # -> esp/NOVAOS/NOVASYS.DLL
python3 tools/build-subsystem-dlls.py   # -> UI.DLL, GL.DLL, VK.DLL
python3 tools/nvp.py pack -m manifest.json -p payload.exe -o esp/NOVAOS/startsystem.nvp
```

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

- `programs/rustwei` is a `#![no_std]` staticlib for `x86_64-pc-windows-msvc`.
  `programs/build_rust.bat` builds it and links `RUSTWEI.EXE` against
  `programs/novaos.def` (documented in `programs/novaos_rust.h`), then packs
  `RUSTWEI.NVP` with the Rust NVP tool.
- `tools/nvp-rs` is a dependency-free Rust implementation of the NVP format and
  a `cargo nvp` subcommand. `cargo nvp build --manifest-path ... -p APP.EXE
  -o APP.NVP` derives the package manifest from `Cargo.toml`, so a Rust
  build can emit a launchable `.NVP` directly (byte-identical to `tools/nvp.py`).
- `programs/ruststd` is a normal, dynamically linked Rust `std` binary built
  with `x86_64-pc-windows-msvc`.  `tools/build-ruststd.sh` (or
  `programs/build_ruststd.bat`) builds it, copies `RUSTSTD.EXE` into
  `esp/NOVAOS`, and runs `tools/check_pe_imports.py` over its import table.
  `RUSTSTD.EXE` exercises native TLS, command line, environment, threads,
  `Mutex`/`Condvar`/`Once`, and file I/O on the writable `N:` RAM drive.

The compatibility layer now provides a real x64 TEB/PEB (`kernel/teb.cpp`),
loader TLS (`.tls` directory, `_tls_index`, TLS callbacks), per-thread
`Tls*`/`Fls*`, real NovaOS tasks behind `CreateThread`, a free-list heap,
working `VirtualFree`/`HeapReAlloc`, file read/write through `CreateFileW`,
and functional SRWLock/CriticalSection/InitOnce/ConditionVariable objects.

## Built-in media (ffmpeg / ffplay)

A dependency-free media subsystem is compiled into the kernel.  It understands
WAV (8/16/24/32-bit PCM or IEEE float), raw s16le stereo PCM, 24/32bpp BMP and
raw RGB24.  No external library, PE program or NVP package is required:

```text
ffprobe DEMO.WAV                         print container and stream details
ffmpeg -i DEMO.WAV -f pcm N:DEMO.PCM      decode/resample to 44.1 kHz stereo PCM
ffmpeg -i DEMO.BMP -f rgb24 N:DEMO.RGB    decode BMP to raw RGB24
ffmpeg -i DEMO.BMP -f bmp N:COPY.BMP      copy/convert images on the RAM drive
ffplay -nodisp DEMO.WAV                  play through AC'97 without opening a window
ffplay DEMO.BMP                          show the image in the Media Player window
media                                    open the Media Player from the dock / Start menu
```

Any file under `esp/NOVAOS/` must be listed in `PROGRAMS.LST` to be preloaded
into the boot filesystem.  `DEMO.WAV` and `DEMO.BMP` are included as ready-to-use
fixtures.  Generated files land on the writable `N:` RAM drive, so conversions
survive until reboot.  Media Player controls: `PLAY`, `STOP`, `CLOSE` buttons,
`Space`/`P` to replay and `Esc` to close.

PE programs can also call `nova_audio_ready`, `nova_audio_rate`,
`nova_audio_play(frames, count, rate)` and `nova_audio_stop` (declared in
`programs/novaos_rust.h` / `programs/novaos_api.h`); the kernel resamples any
rate to the AC'97 DAC and plays interleaved stereo s16 frames.

## Status / limits

- Real Intel/AMD/NVIDIA mode-setting is not implemented; only the generic LFB
  and GOP fallback are available on such hardware.
- NTFS, FAT32 and exFAT data partitions are readable (read-only) by the kernel
  via the legacy ATA/IDE controller; USB mass storage (xHCI MSC/BOT) is detected
  at the controller level but has no bulk-data stack yet, so a bootable USB
  runs programs from the ESP preload rather than reading the exFAT data volume
  over USB. AHCI/NVMe and ReFS are not implemented.
- The Win32 layer covers static-CRT console programs, dynamically linked Rust
  `std` binaries and PE32+ DLLs; it still has no real windows, SEH unwinding,
  or GUI subsystem.
- Built-in media covers uncompressed WAV/PCM/BMP/RGB only.  Compressed codecs
  and containers (MP3, AAC, H.264, MP4, …) are not implemented.

## Python on NovaOS

`PYTHON.EXE` is RustPython built for `x86_64-pc-windows-msvc` as a *pure
interpreter* (no frozen stdlib); the standard library ships separately as
`PYTHON.LIB`, a flat archive (`PYLIB001` header, name + payload pairs) that the
Win32 shim exposes as the virtual directory `C:/lib`.  Import works because the
shim answers attribute queries, `FindFirstFileW` and directory opens for that
virtual tree; `pylib` in the shell prints a self-test of every stage.

Build and deploy:

```bash
cd programs/rustpython
cargo build --release --target x86_64-pc-windows-msvc \
  --no-default-features \
  --features stdio,stdlib,importlib,threading,ssl-rustls-aws-lc,host_env,ucd_3_2_0
python tools/make_pylib.py          # regenerate PYTHON.LIB from the stdlib tree
python tools/deploy_python.py --patch-sse
```

`--patch-sse` rewrites unaligned `movdqa` loads to `movdqu` inside `.text` only;
the kernel maps sections page-aligned, so 16-byte alignment is not guaranteed.

### Known issue

The interpreter now gets past module search, `encodings` and the frozen
bootstrap, then takes a `#GP` inside the image (`rip` inside `.text`, `rcx =
0xffff000c`).  Next step is to bisect that fault with `fstrace N` plus a symbol
lookup on the reported `rip`.

## Pushing without `git push`

Some networks refuse `CONNECT github.com:443` (git reports
`CONNECT tunnel failed, response 502`) while `api.github.com` stays reachable.
`tools/push_api.py` builds the commit through the REST API instead - blobs are
read with `git cat-file`, so submodule pointers and binaries land intact:

```bash
python tools/push_api.py --owner zhangjiashu210303 --repo NovaOS --sync
python tools/push_api.py --owner zhangjiashu210303 --repo NovaOS --verify   # expect MATCH
```

After an API push the remote commit is content-identical but not the same
object as the local one, so align them once with
`git fetch origin && git reset --hard origin/main`.

The interpreter sources live in the nested repo `programs/rustpython`; the
local deltas (no stacker, 2000 frame limit, doc-blob fallback, importlib
bootstrap fix) are exported to `patches/rustpython-novaos.patch` so they are
backed up with this repository:

```bash
git -C programs/rustpython apply ../../patches/rustpython-novaos.patch
```
