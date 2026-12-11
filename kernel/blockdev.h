#pragma once

#include "types.h"
#include "ata.h"

// Unified block-device layer.  Every real storage device (ATA hard disk,
// ATAPI CD/DVD, floppy) is exposed through one index-based read/write API so
// the volume manager and FAT32/NTFS drivers do not need to know the details.

enum BdType {
    BD_TYPE_ATA    = 1,
    BD_TYPE_ATAPI  = 2,
    BD_TYPE_FLOPPY = 3,
};

struct BlockDevice {
    u8  type;            // BdType
    u8  present;
    u8  backend;         // which ATA device index (for ATA/ATAPI), or floppy drive
    u32 sectorSize;      // 512 / 2048
    u64 sectors;         // capacity in sectors
    char name[48];       // human-readable, e.g. "ATA0 Master (QEMU HARDDISK)"
};

// Enumerate hardware.  Calls AtaEnumerate() and probes floppy. Returns count.
int  BdEnumerate();
int  BdCount();
const BlockDevice* BdInfo(int index);

// Read/write `count` sectors at `lba`.  Returns true on success.
bool BdRead(int index, u64 lba, u32 count, void* buf);
bool BdWrite(int index, u64 lba, u32 count, const void* buf);

// Find a block device by its ATA backend index (used by legacy code paths).
int  BdFindAta(int ataIndex);

// Cumulative I/O counters (bytes transferred and operation count) since boot.
// Argus samples their deltas to draw the live disk-throughput graph.
void BdStats(u64* readBytes, u64* writeBytes, u64* readOps, u64* writeOps);
