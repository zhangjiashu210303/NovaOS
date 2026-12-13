#pragma once

#include "types.h"

// Unified read-only file system front end.  Prefers the NTFS volume when it
// is mounted, and otherwise falls back to files preloaded from the boot ESP.
bool FsReady();
usize FsFileSize(const char* name);
usize FsReadFile(const char* name, void* out, usize cap);
void FsList(char* out, usize cap);
const char* FsSource();
