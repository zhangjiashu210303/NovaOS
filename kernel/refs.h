#pragma once
#include "types.h"

// Minimal, read-only ReFS support.  ReFS v3 stores metadata in self-describing
// blocks; a full directory walk needs the checkpoint -> object-table B+-tree
// plus the virtual-to-physical container mapping, which is out of scope here.
// This driver reliably parses the volume boot record and the primary SUPB
// superblock and reports stable volume information.  File enumeration is
// intentionally empty (reported as limited read-only).

struct RefsVolume {
    u8  mounted;
    int bd;
    u64 partLba;
    u16 bytesPerSector;
    u32 sectorsPerCluster;
    u64 totalSectors;
    u64 clusterSize;
    u8  verMajor;
    u8  verMinor;
    u64 serial;
    u64 bytesPerContainer;
    u64 superblockLba;     // absolute LBA of primary SUPB
    u64 checkpoint1;       // virtual block number of primary CHKP
    u64 checkpoint2;       // virtual block number of secondary CHKP
};

bool RefsMount(RefsVolume* vol, int bd, u64 partLba);
void RefsInfo(const RefsVolume* vol, char* out, usize cap);
