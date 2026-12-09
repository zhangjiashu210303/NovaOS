#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// VirtIO: device discovery + the virtio-gpu 2D scanout driver.
//
// VirtIO is the "universal" device model: one specification covers GPU, NIC,
// block, input, console, sound, rng, rtc, socket and 9p.  The wire format
// follows VirtIO 1.x PCI:
//   vendor specific capability (id 0x09)
//     +0 cfg_type  1=common 2=notify 3=isr 4=device
//     +3 bar index  +4 offset (u32)  +8 length (u32)
//     (+16 notify_off_multiplier for cfg_type 2)
//   common cfg:  +0x00 device_feature  +0x12 num_queues  +0x14 device_status
//                +0x16 queue_select    +0x18 queue_size  +0x1c queue_enable
//                +0x1e queue_notify_off +0x20 desc +0x28 avail +0x30 used
// ---------------------------------------------------------------------------

bool VirtioInit();                     // scan PCI, map config space, log
int  VirtioCount();
// One human-readable line per device, e.g.
//   "gpu  [1af4:1050] 3q common@febd0000 dev@febd1000"
const char* VirtioLine(int index);
void VirtioSummary(char* out, usize cap);

// ---------------------------------------------------------------------------
// virtio-gpu (2D, control queue 0)
//
// Bring-up sequence: reset -> ACKNOWLEDGE/DRIVER -> negotiate VIRTIO_F_VERSION_1
// -> FEATURES_OK -> build the control virtqueue -> DRIVER_OK -> ask the display
// for its current mode -> CREATE_2D -> ATTACH_BACKING -> SET_SCANOUT.
//
// The resource is backed by a contiguous block of guest RAM that the kernel
// draws into directly (identity mapped, so VA == PA).  Everything the device
// is told about lives in that block; `out->surface` is the pixels.
// ---------------------------------------------------------------------------
struct VirtioGpuMode {
    u32  width, height;      // resource / scanout geometry
    u32  stride;             // bytes per row (== width * 4)
    void* surface;           // guest RAM the kernel renders into
    u64  surfacePhys;
    u32  resourceId;
};

// Returns false when no virtio-gpu device exists or bring-up failed.  Failure
// is reported through VirtioGpuStatus() and leaves the device unbound.
bool VirtioGpuInit(u32 wantW, u32 wantH, VirtioGpuMode* out);
bool VirtioGpuReady();
const char* VirtioGpuStatus();

// Upload a damaged rectangle from guest RAM to the host resource and flush it
// to the scanout.  A full-frame flush is (0, 0, width, height).
bool VirtioGpuFlush(int x, int y, int w, int h);

// --- Extended 2D protocol (mirrors rcore-os/virtio-drivers::gpu and Linux
// drivers/gpu/drm/virtio).  All commands use little-endian fields; x86 is LE.
// Tear down the current scanout/backing/resource and rebuild it at a new size.
// This is the teardown path of rcore's `change_resolution`:
//   SET_SCANOUT(0) -> DETACH_BACKING -> UNREF -> CREATE_2D -> ATTACH -> SET_SCANOUT.
bool VirtioGpuSetMode(u32 width, u32 height);

// Hardware cursor on virtqueue 1.  `argb` is a square ARGB8888 (0xAARRGGBB)
// bitmap of `size`x`size` (size <= 64); QEMU/virtio-gpu expects a 64x64 ARGB
// cursor.  Mirrors rcore `setup_cursor` / `move_cursor`: CREATE_2D(cursor) ->
// ATTACH_BACKING -> TRANSFER_TO_HOST_2D -> UPDATE_CURSOR, then MOVE_CURSOR.
bool VirtioGpuSetupCursor(const u32* argb, u32 size);
bool VirtioGpuMoveCursor(int x, int y);

// VIRTIO_GPU_CMD_GET_EDID (feature bit VIRTIO_GPU_F_EDID).  Copies up to `cap`
// bytes of the scanout's EDID blob into `out` and reports the real length.
bool VirtioGpuGetEdid(u32 scanout, u8* out, u32 cap, u32* outLen);

// Device-specific feature bits actually offered by the device (low dword):
// bit0 VIRGL, bit1 EDID, bit3 RESOURCE_BLOB, ...  Useful for diagnostics.
u32  VirtioGpuDeviceFeatures();
