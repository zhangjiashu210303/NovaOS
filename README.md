# NovaOS

A small 64-bit hobby operating system: NASM + MSVC + QEMU, UEFI-booted, with a
native graphical desktop, a PE32+ program loader, a growing Win32/CRT
compatibility layer, and support for freestanding Rust programs.

## Branches

Two long-lived branches share the same sources but differ in what is committed:

- `main` — release: sources plus the prebuilt programs in `esp/NOVAOS`
  (`.EXE`, `TESTDLL.DLL`) and `disk/ntfs.img.pre-exe`, so a fresh clone can
  boot without a Windows/MSVC toolchain.
- `pre` — pre-release: **sources only, no compiled artifacts**.  Build
  `esp/EFI/BOOT/BOOTX64.EFI` and the programs in `programs/build/` yourself
  before booting, and do not commit the results on this branch.

Changes land on `pre` first and are rebuilt/verified in QEMU there; once a build
passes, `pre` is merged into `main` and the artifacts are regenerated on
`main`.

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
- UEFI (GOP) boot into long mode, own GDT/IDT/paging, 192 MiB kernel heap
  (first-fit free list: `kfree` really returns memory to the arena).
- Native GPU driver (no VBE/VESA): Bochs/QEMU **stdvga** (DISPI), **virtio-gpu**
  2D, generic PCI LFB, with a GOP fallback.
- **Real network stack**: VirtIO 1.0 NIC (feature negotiation, TX/RX
  virtqueues, 12-byte `virtio_net_hdr`), ARP reply resolution, UDP DNS with
  compression-pointer support, a TCP FSM with checksums/ACK/retransmission/FIN,
  and `http <host> <path>` on top of it.  `tcp connect/send/recv/close` exposes
  the socket directly.  QEMU user-mode networking does not answer ARP, so
  `tcp`/`http` need a real peer (a TAP bridge or `-netdev socket`); see FIXES.md §8.
- **802.11 management layer**: real Beacon/Probe/Auth/Assoc frame codecs,
  WPA2-PSK PTK derivation and EAPOL-Key MIC verification, with `wifi selftest`.
  Radio scan needs an 802.11 NIC; QEMU has none, so `wifi scan` reports 0
  instead of fabricating access points.
- `GPU.CFG` selects `driver=`, `width=`, `height=`, `bpp=` and an optional
  forced `mode=` (GOP index) from NTFS or the boot ESP.  The firmware mode list
  is probed by actually calling `SetMode` (some firmware hides the native mode
  from `QueryMode`).  The chosen/best mode is reported on the shell and used for
  the session; it is **not** written to `\NOVAOS\MODES.TXT` — firmware FAT
  writes can hang on real USB media, so that write path is disabled.
- Adaptive UI: large panels render at a 1920x1080 logical surface and scale up,
  while panels below 1440 px wide switch to a compact 8x16 font and tighter
  layout (so 1024x768 is readable instead of oversized).
- Smooth pointer: static chrome is cached in a background buffer, and a mouse
  move only restores the cursor underlay and blits the small dirty rectangle.
- PS/2 mouse with a Windows-style arrow cursor, keyboard, AC'97 audio,
  cooperative multitasking (interrupts keep time and collect input; switching
  only happens at `thread_yield()`), NTFS read-only.
- ACPI power management: `poweroff` walks RSDP -> RSDT/XSDT -> FADT, parses
  `_S5_` from the DSDT and performs the real S5 transition (QEMU ports are a
  fallback).  The status bar and `sysinfo` report total physical RAM from the
  UEFI memory map, separate from the 192 MiB kernel heap.
- **`.NVP` native program format** (`kernel/nvp.h`): 64-byte header, magic
  `4E 56 4F 53 50 52 47 01`, ABI v2, fixed load base.  No PE/COFF, no `MZ`, no
  Win32 layer, no dynamic loader — programs are linked at `0x20000000` with
  zero relocations and mapped straight in.  The 160-byte `NvpApi` table (19
  entries) is passed in RCX; a compile-time assert pins every field offset.
- **Rust browser engine** (`programs/rust-browser`): parse → style → layout →
  paint, written in `no_std` Rust for `x86_64-unknown-none` and shipped as a
  280 KB `.NVP` image.  `tools/build_rust_nvp.sh` + `tools/mknvp_elf.py`
  produce it.
- **WordCraft-compatible word processor** (`programs/rust-office`,
  `WCRAFT.NVP`): a native NVP program built from the *real* core of
  [storytold/wordcraft](https://github.com/storytold/wordcraft) (ECMA-376 /
  WordprocessingML).  It opens genuine `.docx` files — ZIP central directory,
  deflate via `miniz_oxide`, `word/document.xml` → paragraphs/runs with bold,
  italic, underline, size, colour, headings, lists and CJK — and renders a
  Word/WPS-style ribbon UI (tabs, groups, ruler, page view, status bar).
  Live keyboard editing, tab switching and word/char counts work.  No PE, no
  Windows layer: `run \NOVAOS\WCRAFT.NVP` opens `\NOVAOS\TEST.DOCX`.
- **Fault containment**: each program runs on a private 4 MiB stack above a
  2 MiB guard hole, with the first 2 MiB of address space unmapped, and `#PF`
  / `#DF` run on an IST2 fault stack.  Null writes, divide-by-zero, `ud2`,
  stack overflow and `#GP` all end at a `setjmp` recovery point; `crashtest`
  proves five of them in a row without the shell noticing.
- **Real SMP**: ACPI MADT → LAPIC → 16-bit trampoline at `0x6000` →
  INIT-SIPI-SIPI.  `smp bench` runs one FNV-1a job split across cores and
  reports the speedup plus an L1-blocked vs. streaming vs. strided cache
  comparison.  `cpu` prints the CPUID topology and L1/L2/L3 descriptors.
- Built-in **nova browser** view (local page skeleton with scrolling), the
  starting point for the HTML/CSS subset and network stack.
- PE32+ loader with base relocations, by-name import resolution, and the
  `nova_*` native API (`nova_print`, `nova_alloc`, `nova_exit`, ...).
- Fault containment: a CPU exception (page fault, divide-by-zero, invalid
  opcode) inside a loaded program unwinds that program back to the shell and
  closes its task instead of halting the machine.  `RaiseException` — reached by
  Rust `panic!` and C++ `throw` — ends the program the same way.
- Win32/CRT shim so static-CRT (`/MT`) MSVC programs run.
- PE32+ DLL loader: `LoadLibraryA/W`, `LoadLibraryExA/W`, `GetProcAddress`,
  `FreeLibrary`, `GetModuleHandle*` and `DisableThreadLibraryCalls`, with base
  relocations, export/import resolution, `DllMain(DLL_PROCESS_ATTACH/DETACH)`
  and dependency reference counting.  Known system DLL names resolve to the
  built-in Win32 shim; images stay mapped for the session and a later load maps
  a fresh copy.
- USB boot: the ESP is preloaded (`\NOVAOS`) through UEFI `SimpleFileSystem`
  so `ls`/`cat`/`run` work on real hardware without an NTFS volume.  This is a
  firmware file-service preload, **not** a USB mass-storage driver; the kernel
  cannot read a USB stick on its own.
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

- **`.NVP` programs (the native path)**: `programs/rust-browser`,
  `programs/rust-hello` and `programs/rust-crash` are `#![no_std]`
  `#![no_main]` crates for `x86_64-unknown-none`.  `tools/build_rust_nvp.sh`
  builds all eight images (`BROWSER`, `RHELLO`, `CNULL`, `CDIV0`, `CUD2`,
  `CSTK`, `CGDT`) into `build-nvp/`.  The kernel then runs them with
  `run browser.nvp`; there is no PE header involved at any point.
- `programs/rustwei` is a `#![no_std]` staticlib for `x86_64-pc-windows-msvc`.
  `programs/build_rust.bat` builds it and links `RUSTWEI.EXE` against
  `programs/novaos.def` (documented in `programs/novaos_rust.h`).
- `programs/ruststd` is a normal, dynamically linked Rust `std` binary built
  with `x86_64-pc-windows-msvc`.  `tools/build-ruststd.sh` (or
  `programs/build_ruststd.bat`) builds it, copies `RUSTSTD.EXE` into
  `esp/NOVAOS`, and runs `tools/check_pe_imports.py` over its import table.
  `RUSTSTD.EXE` exercises native TLS, command line, environment, threads,
  `Mutex`/`Condvar`/`Once`, and file I/O on the writable `N:` RAM drive.
- **`programs/nova_std` — the native Rust standard library.**  This crate is
  deliberately named `std` (`[lib] name = "std"`).  A program declares
  `std = { package = "nova_std", path = "../nova_std" }` and then writes
  *ordinary Rust*: `use std::fs; println!(...); Vec::new()`.  It is `#![no_std]`
  for `x86_64-unknown-none` — no PE, no CRT, no libc.  It re-exports the full
  upstream `core` and `alloc` (`vec`, `string`, `boxed`, `rc`, `collections`,
  `fmt`, `iter`, `cmp`, …) and implements the OS-backed modules on top of the
  NVP ABI: `io` (Read/Write/Error/stdout/stderr), `fs` (File, read/write,
  read_to_string, metadata, read_dir), `path`, `time` (Instant/SystemTime),
  `env`, `process`, `thread`, `sync` (Mutex/RwLock/Arc/Once/atomics) and `net`.
  This is the substrate that lets large Rust codebases (WordCraft-class) be
  ported as native NVP programs by resetting only their UI layer.  It is built
  by the ABI-v4 kernel additions in `kernel/nvp.{h,cpp}` (writable filesystem,
  wall clock, monotonic clock, RNG, args/env appended at stable offsets).
- **`programs/std-demo` (`STDDemo.NVP`)** is the proof: a normal `use std::…`
  program covering collections, file I/O, `Read`/`Write`, `path`, `env`,
  `time`, `sync` and `println!`, shipped as a 40 KB NVP image.  Verified in QEMU:
  `std-demo: println! works, sum=140` → `exited (code 0)`.

The compatibility layer now provides a real x64 TEB/PEB (`kernel/teb.cpp`),
loader TLS (`.tls` directory, `_tls_index`, TLS callbacks), per-thread
`Tls*`/`Fls*`, real NovaOS tasks behind `CreateThread`, a free-list heap,
working `VirtualFree`/`HeapReAlloc`, file read/write through `CreateFileW`,
and functional SRWLock/CriticalSection/InitOnce/ConditionVariable objects.

## Status / limits

- Real Intel/AMD/NVIDIA mode-setting is not implemented; only the generic LFB
  and GOP fallback are available on such hardware.
- NTFS and the exFAT data partition are read-only; exFAT is readable (MBR
  partitioned, root directory only).  USB mass storage is not readable by the
  kernel — programs boot from the ESP preload.
- The Win32 layer covers static-CRT console programs, dynamically linked Rust
  `std` binaries and PE32+ DLLs; it still has no real windows, SEH unwinding,
  or GUI subsystem.

## Python on NovaOS

`PYTHON.EXE` is RustPython built for `x86_64-pc-windows-msvc` as a *pure
interpreter* (no frozen stdlib); the standard library ships separately as
`PYTHON.LIB`, a flat archive (`PYLIB001` header, name + payload pairs) that the
Win32 shim exposes as the virtual directory `C:/lib`.  Import resolution is
implemented — the shim answers attribute queries, `FindFirstFileW` and directory
opens for that virtual tree — but the interpreter is **not runnable yet**: it
takes a `#GP` before the REPL (see *Known issue*).  `pylib` in the shell prints a
self-test of every stage.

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
