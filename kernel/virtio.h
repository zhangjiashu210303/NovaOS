#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// VirtIO PCI probe (stage 1: detection only).
//
// VirtIO is the "universal" device model: one specification covers GPU, NIC,
// block, input, console, sound, rng, rtc, socket and 9p.  This module only
// discovers the devices and their capabilities so the rest of the kernel can
// decide what to bind; no queues are created and no device state is changed.
//
// The wire format follows the VirtIO 1.x PCI layout:
//   vendor specific capability (id 0x09)
//     +0 cfg_type  1=common 2=notify 3=isr 4=device
//     +3 bar index
//     +4 offset (u32)   +8 length (u32)
//   common cfg:  +0x00 device_feature  +0x12 num_queues  +0x14 device_status
// ---------------------------------------------------------------------------

bool VirtioInit();                     // scan PCI, map config space, log
int  VirtioCount();
// One human-readable line per device, e.g.
//   "gpu  [1af4:1050] 3q common@febd0000 dev@febd1000"
const char* VirtioLine(int index);
void VirtioSummary(char* out, usize cap);
