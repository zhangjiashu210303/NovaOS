#pragma once

#include "types.h"

// FAT32 read/write driver operating on a block device + partition LBA offset.
// Supports long file names (LFN), cluster-chain allocation, file create/delete
// and truncate.  Write-back updates FAT tables, directory entries and FSInfo.

struct Fat32Volume {
    u8  mounted;
    int bd;                 // block device index
    u64 partLba;            // partition start sector (relative to device)
    u64 totalSectors;       // partition size in sectors

    u16 bytesPerSector;
    u8  sectorsPerCluster;
    u16 reservedSectors;
    u8  numFats;
    u32 fatSize;            // sectors per FAT
    u32 rootCluster;
    u32 fsinfoSector;

    u64 fatLba[2];          // absolute LBA of each FAT copy
    u64 dataLba;            // absolute LBA of data region (cluster 2)
    u32 clusterCount;
    u32 freeCount;
    u32 nextFree;           // hint for allocation
    char label[12];
};

// Mount a FAT32 volume. `bd` is the block-device index, `partLba`/`totalSectors`
// define the partition (0/0 = whole device, e.g. a floppy or FAT-formatted disk).
bool Fat32Mount(Fat32Volume* vol, int bd, u64 partLba, u64 totalSectors);
bool Fat32IsMounted(const Fat32Volume* vol);

// Directory listing. Names are UTF-8 (LFN when present), NUL-terminated,
// at most 255 bytes. Returns number of entries written (<= max).
struct Fat32Entry {
    char name[256];
    u64  size;
    u8   isDir;
    u32  cluster;
};
int  Fat32List(Fat32Volume* vol, const char* path, Fat32Entry* out, int max);

// File read: returns bytes read into `out` (up to cap).
usize Fat32ReadFile(Fat32Volume* vol, const char* path, void* out, usize cap);
usize Fat32FileSize(Fat32Volume* vol, const char* path);
bool  Fat32Exists(Fat32Volume* vol, const char* path);

// Write: creates/truncates the file and writes `size` bytes.
bool Fat32WriteFile(Fat32Volume* vol, const char* path, const void* data, u32 size);
bool Fat32CreateDir(Fat32Volume* vol, const char* path);
bool Fat32Delete(Fat32Volume* vol, const char* path);

// Format a whole block device as FAT32 (writes BPB, FAT, root dir, FSInfo).
// Used by the `format` shell command.  Destructive.
bool Fat32Format(int bd);
