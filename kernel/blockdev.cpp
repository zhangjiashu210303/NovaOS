#include "blockdev.h"
#include "floppy.h"
#include "serial.h"
#include "format.h"

// Unified block-device table.  Populated at boot by BdEnumerate(); the volume
// manager and filesystem drivers address devices by index.

struct BdEntry { BlockDevice dev; };
static BdEntry g_bd[8];
static int g_bdCount = 0;

int BdEnumerate()
{
    g_bdCount = 0;

    // ATA hard disks + ATAPI optical drives.  AtaInit() already enumerated
    // the ATA bus at boot; re-probing here would soft-reset the controller and
    // produce nondeterministic device sets (drive letters would drift).
    // Reuse that stable table, probing only if nothing was found.
    int ata = AtaDeviceCount();
    if (ata == 0) ata = AtaEnumerate();
    for (int i = 0; i < ata && g_bdCount < 8; ++i) {
        const AtaDevice* a = AtaDeviceAt(i);
        if (!a || !a->present) continue;
        BlockDevice* b = &g_bd[g_bdCount].dev;
        memset(b, 0, sizeof(*b));
        if (a->kind == ATA_KIND_ATA) {
            b->type = BD_TYPE_ATA;
            b->sectorSize = 512;
            b->sectors = a->sectors;
        } else {
            b->type = BD_TYPE_ATAPI;
            b->sectorSize = 2048;
            b->sectors = 0; // capacity queried on demand
        }
        b->present = 1;
        b->backend = (u8)i;
        format(b->name, sizeof(b->name), "IDE%d %s: %s",
               a->channel, a->slave ? "Slave" : "Master", a->model);
        ++g_bdCount;
    }

    // Floppy drive.
    if (FloppyInit() && g_bdCount < 8) {
        const FloppyInfo* f = FloppyInfoGet();
        BlockDevice* b = &g_bd[g_bdCount].dev;
        memset(b, 0, sizeof(*b));
        b->type = BD_TYPE_FLOPPY;
        b->present = 1;
        b->backend = 0;
        b->sectorSize = 512;
        b->sectors = f->sectors;
        strncpy(b->name, "Floppy 0: 1.44MB", sizeof(b->name) - 1);
        ++g_bdCount;
    }

    serial_printf("BlockDev: %d device(s) enumerated\n", g_bdCount);
    return g_bdCount;
}

int BdCount() { return g_bdCount; }

const BlockDevice* BdInfo(int index)
{
    if (index < 0 || index >= g_bdCount) return 0;
    return &g_bd[index].dev;
}

bool BdRead(int index, u64 lba, u32 count, void* buf)
{
    if (index < 0 || index >= g_bdCount) return false;
    const BlockDevice* b = &g_bd[index].dev;
    switch (b->type) {
        case BD_TYPE_ATA:    return AtaReadEx((int)b->backend, lba, count, buf);
        case BD_TYPE_ATAPI:  return AtapiRead((int)b->backend, lba, count, buf);
        case BD_TYPE_FLOPPY: return FloppyRead(lba, count, buf);
        default: return false;
    }
}

bool BdWrite(int index, u64 lba, u32 count, const void* buf)
{
    if (index < 0 || index >= g_bdCount) return false;
    const BlockDevice* b = &g_bd[index].dev;
    switch (b->type) {
        case BD_TYPE_ATA:    return AtaWriteEx((int)b->backend, lba, count, buf);
        case BD_TYPE_FLOPPY: return FloppyWrite(lba, count, buf);
        // ATAPI CD/DVD is read-only (unless burn support is added).
        default: return false;
    }
}

int BdFindAta(int ataIndex)
{
    for (int i = 0; i < g_bdCount; ++i)
        if (g_bd[i].dev.type == BD_TYPE_ATA && (int)g_bd[i].dev.backend == ataIndex)
            return i;
    return -1;
}
