#include "ata.h"
#include "serial.h"

// QEMU run-test.bat attaches the NTFS image as IDE index 2: secondary master.
static const u16 ATA_BASE = 0x170;
static const u16 ATA_CTRL = 0x374;
static const u8  ATA_SELECT = 0xE0;   // master drive + LBA addressing
static char g_model[41];

static void delay400ns()
{
    io_wait(); io_wait(); io_wait(); io_wait();
}

static bool wait_not_busy(u16 base)
{
    for (u32 i = 0; i < 2000000; ++i) {
        if ((inb(base + 7) & 0x80) == 0)
            return true;
    }
    return false;
}

static bool wait_drq(u16 base)
{
    for (u32 i = 0; i < 2000000; ++i) {
        u8 status = inb(base + 7);
        if (status & 0x01)
            return false;               // ERR
        if (status & 0x08)
            return true;                // DRQ
    }
    return false;
}

bool AtaInit()
{
    outb(ATA_CTRL + 2, 0x04);            // soft reset, then IRQs disabled
    io_wait();
    outb(ATA_CTRL + 2, 0x04);
    io_wait();
    outb(ATA_CTRL + 2, 0x00);

    outb(ATA_BASE + 6, ATA_SELECT);
    delay400ns();
    if (!wait_not_busy(ATA_BASE)) {
        serial_printf("ATA: secondary master not ready\n");
        return false;
    }
    outb(ATA_BASE + 7, 0xEC);            // IDENTIFY
    if (!wait_drq(ATA_BASE)) {
        serial_printf("ATA: IDENTIFY failed\n");
        return false;
    }
    u16 words[256];
    for (int i = 0; i < 256; ++i)
        words[i] = inw(ATA_BASE);
    memset(g_model, 0, sizeof(g_model));
    for (int i = 0; i < 20; ++i) {
        u16 w = words[27 + i];
        g_model[i * 2] = (char)(w >> 8);
        g_model[i * 2 + 1] = (char)(w & 0xFF);
    }
    g_model[40] = 0;
    serial_printf("ATA: %s\n", g_model);
    return true;
}

bool AtaReadSectors(u64 lba, u32 count, void* buffer)
{
    if (!count || count > 128)
        return false;
    u16* dst = (u16*)buffer;
    u64 flags = irq_save();

    outb(ATA_BASE + 6, (u8)(ATA_SELECT | ((lba >> 24) & 0x0F)));
    delay400ns();
    if (!wait_not_busy(ATA_BASE)) {
        serial_printf("ATA: busy timeout before read, status=%02X\n", inb(ATA_BASE + 7));
        irq_restore(flags);
        return false;
    }
    outb(ATA_BASE + 2, (u8)count);
    outb(ATA_BASE + 3, (u8)(lba & 0xFF));
    outb(ATA_BASE + 4, (u8)((lba >> 8) & 0xFF));
    outb(ATA_BASE + 5, (u8)((lba >> 16) & 0xFF));
    outb(ATA_BASE + 7, 0x20);            // READ SECTORS (LBA28)

    bool ok = true;
    for (u32 sector = 0; sector < count; ++sector) {
        if (!wait_drq(ATA_BASE)) {
            serial_printf("ATA: read lba=%u failed status=%02X err=%02X select=%02X\n",
                          (u32)lba, inb(ATA_BASE + 7), inb(ATA_BASE + 1), inb(ATA_BASE + 6));
            ok = false;
            break;
        }
        for (int w = 0; w < 256; ++w)
            dst[sector * 256 + w] = inw(ATA_BASE);
    }
    irq_restore(flags);
    return ok;
}

bool AtaWriteSectors(u64 lba, u32 count, const void* buffer)
{
    if (!count || count > 128)
        return false;
    const u16* src = (const u16*)buffer;
    u64 flags = irq_save();

    outb(ATA_BASE + 6, (u8)(ATA_SELECT | ((lba >> 24) & 0x0F)));
    delay400ns();
    if (!wait_not_busy(ATA_BASE)) {
        serial_printf("ATA: busy timeout before write, status=%02X\n", inb(ATA_BASE + 7));
        irq_restore(flags);
        return false;
    }
    outb(ATA_BASE + 2, (u8)count);
    outb(ATA_BASE + 3, (u8)(lba & 0xFF));
    outb(ATA_BASE + 4, (u8)((lba >> 8) & 0xFF));
    outb(ATA_BASE + 5, (u8)((lba >> 16) & 0xFF));
    outb(ATA_BASE + 7, 0x30);            // WRITE SECTORS (LBA28)

    bool ok = true;
    for (u32 sector = 0; sector < count; ++sector) {
        if (!wait_drq(ATA_BASE)) {
            serial_printf("ATA: write lba=%u failed status=%02X err=%02X\n",
                          (u32)lba, inb(ATA_BASE + 7), inb(ATA_BASE + 1));
            ok = false;
            break;
        }
        for (int w = 0; w < 256; ++w)
            outw(ATA_BASE, src[sector * 256 + w]);
        io_wait();
        // Wait for the device to commit this sector before offering the next.
        if (!wait_not_busy(ATA_BASE)) {
            serial_printf("ATA: write commit timeout lba=%u\n", (u32)lba);
            ok = false;
            break;
        }
    }
    irq_restore(flags);
    return ok;
}

const char* AtaDriveModel() { return g_model; }
