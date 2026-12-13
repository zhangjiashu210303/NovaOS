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
