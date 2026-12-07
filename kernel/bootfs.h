#pragma once

#include "types.h"

// Files loaded from the boot ESP by the UEFI loader before ExitBootServices.
// This lets NovaOS run programs on real hardware even when no NTFS volume (and
// no USB mass-storage driver) is available.
#define BOOTFS_MAX_FILES 64

bool BootFsAdd(const char* name, const void* data, usize size);
bool BootFsReady();
int  BootFsCount();
const char* BootFsName(int index);
const void* BootFsData(int index);
usize BootFsSize(int index);

int   BootFsIndex(const char* name);
// Zero-copy view of a boot file (no heap allocation).  Used for the large
// Python standard-library archive, where a 40 MiB copy would not fit twice.
const void* BootFsDataName(const char* name, usize* size);

usize BootFsFileSize(const char* name);
usize BootFsReadFile(const char* name, void* out, usize cap);
void  BootFsList(char* out, usize cap);
