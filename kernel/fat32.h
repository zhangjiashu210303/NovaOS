#pragma once

#include "types.h"

// Read-only FAT32 support (MBR partition probe + FAT chain + root/long names).
bool Fat32Init();
bool Fat32Ready();
usize Fat32FileSize(const char* name);
usize Fat32ReadFile(const char* name, void* out, usize cap);
int  Fat32Snapshot(char (*names)[64], u64* sizes, int max);

// Writable FAT32 support.
bool Fat32WriteFile(const char* name, const void* data, usize size, bool append);
bool Fat32Create(const char* name);
bool Fat32Delete(const char* name);
