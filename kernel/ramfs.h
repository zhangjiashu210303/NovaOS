#pragma once

#include "types.h"

// A small writable in-memory file system.  It backs real CRUD in the file
// manager and gives Rust applications somewhere to persist documents and
// images for the duration of the session.  Files are kept in kernel heap;
// the ESP/NTFS volumes stay read-only.
//
// Names are case-insensitive ASCII, at most 63 bytes, with an optional
// extension.  Directories are represented as entries with the `dir` flag;
// a path like "docs/note.txt" is matched on its base name for simplicity,
// mirroring the flat view used by the rest of NovaOS.

#define RAMFS_MAX_FILES 128
#define RAMFS_FILE_MAX  (2u * 1024u * 1024u)   // 2 MiB per file (images)

bool RamFsInit();
bool RamFsReady();

// Create a file or directory.  Returns false if it already exists or the
// table is full.
bool RamFsCreate(const char* name, bool dir);
bool RamFsCreateDir(const char* name);
inline bool RamFsMkdir(const char* name) { return RamFsCreateDir(name); }

// Delete by name.
bool RamFsDelete(const char* name);
inline bool RamFsRemove(const char* name) { return RamFsDelete(name); }

// Rename / copy.
bool RamFsRename(const char* from, const char* to);
bool RamFsCopy(const char* from, const char* to);

// Overwrite or append raw bytes.  Creating a missing file is implicit.
bool RamFsWrite(const char* name, const void* data, u32 size, bool append);
bool RamFsWriteText(const char* name, const char* text);

// Read up to cap bytes; returns the number actually copied.
u32  RamFsRead(const char* name, void* out, u32 cap);
u32  RamFsFileSize(const char* name);
bool RamFsExists(const char* name);
bool RamFsIsDir(const char* name);

// Iteration (flat, root-level snapshot used by Explorer / FindFirstFile).
int         RamFsCount();
const char* RamFsName(int index);
u32         RamFsSize(int index);
bool        RamFsDir(int index);
int         RamFsSnapshot(char (*names)[64], u64* sizes, int max);
