#pragma once

#include "types.h"

// A real virtio 1.0 network device: feature negotiation, two virtqueues and
// synchronous TX/RX.  NetInit() probes this first and falls back to e1000.
bool VirtioNetInit(u8 mac[6]);
bool VirtioNetSend(const u8* frame, usize len);
bool VirtioNetRecv(u8* frame, usize* cap);
void VirtioNetStatus(char* out, usize cap);

// Cumulative RX/TX packet and byte counters since boot (used by Argus).
void VirtioNetStats(u64* rxPackets, u64* txPackets, u64* rxBytes, u64* txBytes);
