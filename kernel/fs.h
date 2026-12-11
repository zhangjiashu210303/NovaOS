#pragma once

#include "types.h"

// Unified file system front end.  Routes by drive letter to the volume
// manager (FAT32/NTFS/exFAT/RAM/ESP), falling back to the legacy read-only
// NTFS/ESP path for bare names.

bool FsReady();
usize FsFileSize(const char* name);
usize FsReadFile(const char* name, void* out, usize cap);
void FsList(char* out, usize cap);
const char* FsSource();

// Real write support (routes by drive letter, e.g. "D:\file.txt").
bool  FsWriteFile(const char* name, const void* data, u32 size);
bool  FsDelete(const char* name);
bool  FsCreateDir(const char* name);
usize FsFileSizeV(const char* name);

// Drive enumeration for the shell / task manager / Win32 layer.
// Fills `letters` (e.g. "ACDNZ"), `types` (FsType codes) and `models`.
int   FsListDrives(char* letters, u8* types, char (*models)[48], int max);
