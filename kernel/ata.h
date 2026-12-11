#pragma once

#include "types.h"

// ATA/ATAPI mass-storage driver.
//
// Enumerates all four legacy IDE channels (primary/secondary x master/slave),
// distinguishes ATA hard disks from ATAPI CD/DVD drives, supports LBA28 and
// LBA48 reads/writes, and keeps a backwards-compatible single-device API
// (`AtaReadSectors`) used by the NTFS/exFAT readers.

enum AtaKind {
    ATA_KIND_NONE   = 0,
    ATA_KIND_ATA    = 1,   // hard disk
    ATA_KIND_ATAPI  = 2,   // CD/DVD-ROM
};

struct AtaDevice {
    u8  kind;               // AtaKind
    u8  present;
    u8  channel;            // 0 = primary, 1 = secondary
    u8  slave;              // 0 = master, 1 = slave
    u16 ioBase;             // 0x1F0 or 0x170
    u16 ctrlBase;           // 0x3F6 or 0x376
    u64 sectors;            // total addressable sectors (LBA48 if large)
    u32 sectorSize;         // 512 for ATA, 2048 for ATAPI
    u8  lba48;              // LBA48 supported
    char model[41];
};

// Probe all channels. Call once at boot. Returns number of devices found.
int  AtaEnumerate();
int  AtaDeviceCount();
const AtaDevice* AtaDeviceAt(int index);

// Read/write `count` sectors starting at `lba` from device `index`.
// `count` is capped at 128 per call. Returns true on success.
bool AtaReadEx(int index, u64 lba, u32 count, void* buf);
bool AtaWriteEx(int index, u64 lba, u32 count, const void* buf);

// ATAPI CD/DVD: read `count` sectors (2048 bytes each) using READ(10).
bool AtapiRead(int index, u64 lba, u32 count, void* buf);

// Backwards-compatible API (secondary master, the old NOVA-DATA disk).
bool AtaInit();
bool AtaReadSectors(u64 lba, u32 count, void* buffer);
bool AtaWriteSectors(u64 lba, u32 count, const void* buffer);
const char* AtaDriveModel();
