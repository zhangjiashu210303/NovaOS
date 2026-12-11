#pragma once
#include "types.h"

// Minimal ISO9660 reader for CD/DVD (ATAPI) volumes.  Read-only.
struct IsoVolume {
    u8  mounted;
    int bd;            // block device index
    u64 rootExtent;    // LBA of root directory
    u32 rootSize;
};

bool IsoMount(IsoVolume* vol, int bd);
void IsoVolumeId(IsoVolume* vol, char* out, usize cap);   // volume label

// Read a file by name from the root directory (case-insensitive, ISO names
// are upper-case with ";1" version suffix).  Returns bytes read.
usize IsoReadFile(IsoVolume* vol, const char* name, void* out, usize cap);
usize IsoFileSize(IsoVolume* vol, const char* name);

// List root directory: names (up to 64 chars), sizes. Returns count.
struct IsoEntry { char name[64]; u32 size; u8 isDir; };
int  IsoList(IsoVolume* vol, IsoEntry* out, int max);
