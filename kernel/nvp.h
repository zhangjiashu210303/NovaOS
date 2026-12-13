#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// NVP — NovaOS Virtual Program package.
//
// A single-file application container: a fixed 64-byte header, a UTF-8 JSON
// manifest, a resource table with embedded data, and the PE32+ payload.
// NovaOS can launch an NVP directly (`run WORDCRAFT.NVP`) without unpacking it
// to disk: the kernel verifies the checksums, keeps the manifest and the
// resource table resident, and maps the payload with the same PE loader used
// for bare .EXE files.  The running program can then read its own manifest and
// resources through nova_nvp_*().
//
//   0  "NVP1"           magic
//   4  u16 version      format version (1)
//   6  u16 header_size  64
//   8  u32 flags        bit0 = payload is a PE32+ image
//  12  u32 payload_off
//  16  u32 payload_len
//  20  u32 manifest_off
//  24  u32 manifest_len
//  28  u32 res_off      0 when the package has no resources
//  32  u16 res_count
//  34  u16 entry_kind   1 = PE32+ x86-64
//  36  u32 payload_crc  CRC-32 (IEEE) of the payload bytes
//  40  u32 manifest_crc
//  44  u32 total_len
//  48  u32 build        seconds since the Unix epoch
//  52  u8[12] reserved
// ---------------------------------------------------------------------------
#define NVP_HEADER_SIZE 64
#define NVP_MAGIC0 'N'
#define NVP_MAGIC1 'V'
#define NVP_MAGIC2 'P'
#define NVP_MAGIC3 '1'

// Layout of one resource-table entry (44 bytes, little endian):
//   char name[32]; u32 off; u32 len; u32 crc;
#define NVP_RES_ENTRY 44

// Launch an NVP package.  Returns 0 on success, negative loader error.
int NvpRunFile(const char* path);

// True when the file starts with the NVP magic (used by `run` sniffing).
bool NvpIsPackage(const char* path);

// Manifest / resources of the package that is currently running.  Both return
// the full length; the copy is truncated to `cap` (with a terminating NUL for
// the manifest).
u32 NvpManifest(char* buf, u32 cap);
u32 NvpResource(const char* name, u8* buf, u32 cap);
const char* NvpSelfName();

// Print one line per installed package (used by the `nvp` shell command).
void NvpListInstalled();
// Print the manifest of a package to the shell.
void NvpPrintInfo(const char* path);
