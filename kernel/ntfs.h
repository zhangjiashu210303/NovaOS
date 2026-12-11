#pragma once

#include "types.h"

bool NtfsInit();
bool NtfsReady();
void NtfsInfo(char* out, usize cap);
void NtfsList(char* out, usize cap);
usize NtfsReadFile(const char* name, char* out, usize cap);
usize NtfsFileSize(const char* name);

// Snapshot the root directory.  Returns the number of entries written (names
// are NUL-terminated ASCII, at most 64 bytes each).  Used by FindFirstFile.
int NtfsRootSnapshot(char (*names)[64], u64* sizes, int max);

// ---- Volume-aware API (block device + partition offset) ---------------------
// Mount an NTFS volume located at `partLba` on block device `bd`.  On success
// subsequent NtfsV* calls operate on that volume.  Returns true on success.
bool NtfsMount(int bd, u64 partLba);
bool NtfsVReady();
int  NtfsVList(char (*names)[64], u64* sizes, int max);
usize NtfsVReadFile(const char* name, void* out, usize cap);
usize NtfsVFileSize(const char* name);
// In-place overwrite of an existing file's allocated clusters.  The new data
// must fit in the file's currently allocated size (no cluster allocation).
bool NtfsVWriteFile(const char* name, const void* data, u32 size);
