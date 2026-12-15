#pragma once

#include "types.h"

// Read-only exFAT support for the NOVA-DATA partition.
bool ExfatInit();
bool ExfatReady();
usize ExfatFileSize(const char* name);
usize ExfatReadFile(const char* name, void* out, usize cap);
int  ExfatSnapshot(char (*names)[64], u64* sizes, int max);

// Writable exFAT support.
bool ExfatWriteFile(const char* name, const void* data, usize size, bool append);
bool ExfatCreate(const char* name);
bool ExfatDelete(const char* name);
