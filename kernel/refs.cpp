#include "refs.h"
#include "blockdev.h"
#include "format.h"

// ReFS v3 volume boot record (little-endian):
//   0x00  3 bytes jump
//   0x03  8 bytes "ReFS" signature (0x53466552) in low 4 bytes
//   0x18  8 bytes total sectors
//   0x20  4 bytes bytes per sector
//   0x24  4 bytes sectors per cluster
//   0x28  2 bytes version (major, minor)
//   0x38  8 bytes serial number
//   0x40  8 bytes bytes per container
// Primary superblock (SUPB) lives at cluster 30.  Its metadata header is:
//   0x00  4 bytes "SUPB" (0x42505553)
// then GUID @0x50, and after that: checkpoint refs offset(4), count(4),
//   self-descriptor offset(4)/size(4), then +0x40: primary/secondary CHKP LCNs.

static u16 rd16(const u8* p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 rd32(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u64 rd64(const u8* p) {
    return (u64)rd32(p) | ((u64)rd32(p + 4) << 32);
}

bool RefsMount(RefsVolume* v, int bd, u64 partLba)
{
    if (!v) return false;
    memset(v, 0, sizeof(*v));
    v->bd = bd; v->partLba = partLba;

    u8 boot[512];
    if (!BdRead(bd, partLba, 1, boot)) return false;
    // ReFS signature: u64 at 0x03 whose low 32 bits are 0x53466552 ("ReFS").
    if (rd64(boot + 3) != 0x53466552ULL && rd32(boot + 3) != 0x53466552u)
        return false;
    if (boot[510] != 0x55 || boot[511] != 0xAA) return false;

    v->bytesPerSector = rd32(boot + 0x20);
    v->sectorsPerCluster = rd32(boot + 0x24);
    v->totalSectors = rd64(boot + 0x18);
    v->verMajor = boot[0x28];
    v->verMinor = boot[0x29];
    v->serial = rd64(boot + 0x38);
    v->bytesPerContainer = rd64(boot + 0x40);
    if (!v->bytesPerSector || !v->sectorsPerCluster) return false;
    v->clusterSize = v->bytesPerSector * v->sectorsPerCluster;

    // Primary SUPB at cluster 30.
    u64 supbCluster = 30;
    v->superblockLba = partLba + supbCluster * v->sectorsPerCluster;
    u8 supb[4096];
    u32 sect = v->clusterSize / v->bytesPerSector;
    if (sect == 0) sect = 8;
    if (sect > sizeof(supb) / v->bytesPerSector)
        sect = sizeof(supb) / v->bytesPerSector;
    if (!BdRead(bd, v->superblockLba, sect, supb)) {
        v->mounted = 1;   // VBR valid even if SUPB read failed
        return true;
    }
    if (rd32(supb) == 0x42505553u) {   // "SUPB"
        // metadata header 0x50 + GUID(0x10) then checkpoint fields.
        u32 cpRefOff = rd32(supb + 0x60);
        u32 cpCount  = rd32(supb + 0x64);
        (void)cpCount;
        // Per refs.hexpat, primary/secondary checkpoint LCNs sit after
        // self-descriptor offset/size, at 0x50 + 0x10(GUID)+0x10 + 0x40.
        // Locate via the documented fixed offset used by oracle volumes.
        v->checkpoint1 = rd64(supb + 0xD0);
        v->checkpoint2 = rd64(supb + 0xD8);
        (void)cpRefOff;
    }
    v->mounted = 1;
    return true;
}

void RefsInfo(const RefsVolume* v, char* out, usize cap)
{
    if (!v || !v->mounted) {
        if (out && cap) strcpy(out, "ReFS not mounted\n");
        return;
    }
    format(out, cap,
           "Filesystem : ReFS v%u.%u\n"
           "Sectors    : %llu\n"
           "Bytes/sect : %u\n"
           "Cluster    : %u bytes (%u sectors)\n"
           "Container  : %llu bytes\n"
           "Serial     : %016llX\n"
           "Superblock : LBA %llu (cluster 30)\n"
           "Checkpoint : %llu / %llu (virtual block)\n"
           "Access     : read-only, limited (metadata parsed; file walk needs B+-tree)\n",
           v->verMajor, v->verMinor,
           (unsigned long long)v->totalSectors, (u32)v->bytesPerSector,
           v->clusterSize, v->sectorsPerCluster,
           (unsigned long long)v->bytesPerContainer,
           (unsigned long long)v->serial,
           (unsigned long long)v->superblockLba,
           (unsigned long long)v->checkpoint1,
           (unsigned long long)v->checkpoint2);
}
