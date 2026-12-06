#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// Native graphics driver layer.
//
// The kernel no longer relies on the firmware's VBE/VESA/GOP mode.  It brings
// up the display device itself through a small set of native drivers:
//
//   * Bochs / QEMU stdvga  (PCI 1234:1111, Bochs DISPI + linear framebuffer)
//   * Virtio-GPU           (PCI 1AF4:1050/1040, 2D scanout)   [where built]
//   * generic PCI LFB      (a card whose BAR already exposes a linear FB)
//
// A configuration file, GPU.CFG, may be stored in the NTFS root.  It selects
// the resolution, colour depth and (optionally) which driver to use.
// ---------------------------------------------------------------------------

struct GpuConfig {
    u32 width;
    u32 height;
    u32 bpp;
    u64 fb_addr;            // explicit linear framebuffer (0 = auto)
    u32 fb_pitch;           // 0 = width * 4
    int mode_index;         // forced firmware GOP mode, -1 = auto
    char driver[24];        // "auto", "stdvga", "virtio", "lfb", ...
};

struct GpuDriverMode {
    u64 fb_phys;
    u32 width;
    u32 height;
    u32 pitch;
    u32 format;             // 1 = BGRX (matches EFI BlueGreenRedReserved)
    u32 bpp;
    void* surface;          // driver-owned back buffer, or nullptr
    char name[48];
};

// Fill cfg with sane defaults (1920x1080x32, auto driver).
void GpuConfigDefaults(GpuConfig* cfg);

// Parse an in-memory GPU.CFG text.  Returns true when at least one setting
// was read.
bool GpuConfigParse(const char* text, GpuConfig* cfg);

// Parse GPU.CFG from the NTFS root.  Returns true when at least one setting
// was read.  Missing file is not an error (defaults are kept).
bool GpuConfigLoadNtfs(GpuConfig* cfg);

// Parse GPU.CFG from files preloaded off the boot ESP.
bool GpuConfigLoadBoot(GpuConfig* cfg);

// Probe PCI and program the first supported display device.  Returns false if
// no native driver could bring up a framebuffer.
bool GpuDriverInit(const GpuConfig& cfg, GpuDriverMode* out);

// Description of the active driver (for the shell status line).
const char* GpuDriverName();

// Set a new mode on the active driver.  Used by the shell `gpu` command.
bool GpuDriverSetMode(u32 width, u32 height, u32 bpp);

// Flush the back buffer to the display.  Returns true when the driver has
// presented it itself (e.g. virtio-gpu); false means the caller should copy
// into the linear framebuffer.
bool GpuDriverPresentFrame();

// Same, but only for a damaged rectangle (cursor fast path).  Drivers that
// present the whole surface may ignore the rectangle.
bool GpuDriverPresentFrameRect(int x, int y, int w, int h);
