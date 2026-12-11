#pragma once

#include "types.h"
#include "blockdev.h"
#include "fat32.h"
#include "iso9660.h"
#include "refs.h"

// Volume manager: enumerates every detected drive/partition, probes its
// filesystem, and exposes one read/write path model used by the shell, the
// unified FS layer and the Win32 compatibility layer.

enum FsType {
    FS_UNKNOWN = 0,
    FS_FAT32   = 1,
    FS_NTFS    = 2,
    FS_REFS    = 3,   // recognized, limited read-only support
    FS_EXFAT   = 4,
    FS_ISO9660 = 5,   // CD/DVD
    FS_FLOPPY  = 6,   // FAT12 on floppy
    FS_BOOTFS  = 7,   // ESP preload (read-only)
    FS_RAM     = 8,   // RAM drive (writable)
};

struct Volume {
    u8  mounted;
    u8  fsType;        // FsType
    u8  driveLetter;   // 'A'..'Z'
    u8  writable;
    int bd;            // block device index (-1 for virtual volumes)
    u64 partLba;       // partition start sector on the device
    u64 totalSectors;
    char label[16];
    char model[48];
    Fat32Volume fat;   // valid when fsType == FS_FAT32
    IsoVolume iso;      // valid when fsType == FS_ISO9660
    RefsVolume refs;    // valid when fsType == FS_REFS
};

// Probe all block devices, build the volume table. Call once at boot.
int  VolEnumerate();
int  VolCount();
const Volume* VolInfo(int index);
const Volume* VolByLetter(char letter);
const Volume* VolByName(const char* name);   // "C:\..." or "C:" or "C"

// Read/write through a volume by letter. `path` is relative to the volume root.
usize VolRead(char letter, const char* path, void* out, usize cap);
bool  VolWrite(char letter, const char* path, const void* data, u32 size);
usize VolFileSize(char letter, const char* path);
bool  VolExists(char letter, const char* path);
bool  VolDelete(char letter, const char* path);
bool  VolCreateDir(char letter, const char* path);

// List files on a volume (root). Fills name/size/is_dir arrays.
int   VolList(char letter, char (*names)[64], u64* sizes, u8* isDir, int max);
