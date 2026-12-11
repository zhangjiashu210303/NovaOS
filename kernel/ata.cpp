#include "ata.h"
#include "serial.h"

// Legacy IDE controller driver with full channel/drive enumeration.
//
// Channel IO bases: primary 0x1F0/0x3F6, secondary 0x170/0x376.
// Each channel has a master (drive 0) and slave (drive 1) selected via bit 4
// of the drive/head register.  We probe all four, read IDENTIFY data, and keep
// a table used by the volume manager.

struct ChannelCfg { u16 io, ctrl; };
static const ChannelCfg kChannels[2] = {
    { 0x1F0, 0x3F6 },
    { 0x170, 0x376 },
};

// IDENTIFY word indices.
enum {
    IDX_GENERAL   = 0,
    IDX_CYLINDERS = 1,
    IDX_MODEL     = 27,
    IDX_CAPAB     = 49,
    IDX_LBA_SECTORS = 60,   // LBA28 user-addressable sectors
    IDX_LBA48     = 83,     // bit 10 => LBA48 supported
    IDX_LBA48_HI  = 84,     // LBA48 sector count high dword
};

static AtaDevice g_dev[4];
static int g_count = 0;
static char g_model[41];          // legacy: secondary master model

static void delay400ns() { io_wait(); io_wait(); io_wait(); io_wait(); }

static void select_drive(u16 io, u8 slave, bool lba)
{
    outb(io + 6, (u8)(0xE0 | (slave ? 0x10 : 0) | (lba ? 0x40 : 0)));
    delay400ns();
}

static bool wait_not_busy(u16 io)
{
    // Poll BSY clear with a generous timeout, then check ERR/DF.
    for (u32 i = 0; i < 500000; ++i) {
        u8 st = inb(io + 7);
        if (!(st & 0x80)) {                 // BSY clear
            if (st & 0x01) return false;    // ERR
            if (st & 0x20) return false;    // DF
            return true;
        }
    }
    return false;
}

static bool wait_drq(u16 io)
{
    for (u32 i = 0; i < 500000; ++i) {
        u8 st = inb(io + 7);
        if (st & 0x01) return false;        // ERR
        if (st & 0x20) return false;        // DF
        if (st & 0x08) return true;         // DRQ
    }
    return false;
}

static void decode_model(u16* words, char* out)
{
    memset(out, 0, 41);
    for (int i = 0; i < 20; ++i) {
        u16 w = words[IDX_MODEL + i];
        out[i * 2]     = (char)(w >> 8);
        out[i * 2 + 1] = (char)(w & 0xFF);
    }
    out[40] = 0;
    // Trim trailing spaces.
    for (int i = 39; i >= 0 && out[i] == ' '; --i) out[i] = 0;
}

// Wait for DRQ with BSY clear, tolerating ERR (ATAPI sets ERR/ABORT on
// IDENTIFY 0xEC while still returning the 256-word signature block).
static bool wait_drq_raw(u16 io)
{
    for (u32 i = 0; i < 500000; ++i) {
        u8 st = inb(io + 7);
        if (st & 0x08) return true;         // DRQ set -> data available
        if (st & 0x01) return false;        // ERR with no DRQ
    }
    return false;
}

static bool identify(u16 io, u8 slave, u8 cmd, u16* words)
{
    select_drive(io, slave, false);
    // Wait for BSY to clear before issuing a command.
    for (u32 i = 0; i < 500000; ++i)
        if (!(inb(io + 7) & 0x80)) break;
    outb(io + 2, 0);
    outb(io + 3, 0);
    outb(io + 4, 0);
    outb(io + 5, 0);
    outb(io + 7, cmd);
    delay400ns();
    u8 st = inb(io + 7);
    // For IDENTIFY PACKET (0xA1) the ERR bit is normal; use the tolerant wait.
    if (!wait_drq_raw(io)) {
        serial_printf("ATA: identify cmd=%02X no DRQ status=%02X\n", cmd, st);
        return false;
    }
    for (int i = 0; i < 256; ++i) words[i] = inw(io);
    return true;
}

int AtaEnumerate()
{
    g_count = 0;
    memset(g_dev, 0, sizeof(g_dev));
    serial_printf("ATA: probing IDE channels...\n");

    for (int ch = 0; ch < 2; ++ch) {
        const u16 io   = kChannels[ch].io;
        const u16 ctrl = kChannels[ch].ctrl;

        // Disable device IRQs but do NOT assert SRST here: a soft reset makes
        // ATAPI CD/DVD drives assert BSY and stop responding to IDENTIFY in
        // QEMU.  Both ATA and ATAPI devices identify correctly without SRST.
        outb(ctrl, 0x00);
        delay400ns();

        for (u8 slave = 0; slave < 2; ++slave) {
            // Probe presence: select drive, read status. 0xFF means floating bus.
            select_drive(io, slave, false);
            delay400ns();
            u8 st = inb(io + 7);
            serial_printf("ATA: probe ch%d %s status=%02X\n", ch, slave ? "slave" : "master", st);
            if (st == 0xFF || st == 0x00) continue;

            u16 words[256];
            AtaDevice* d = &g_dev[g_count];
            memset(d, 0, sizeof(*d));

            // First try ATA IDENTIFY (0xEC).
            bool got = identify(io, slave, 0xEC, words);
            bool atapi = false;
            if (got) {
                // ATAPI signature in word 0 is 0xEB14 (low 0x14, high 0xEB)
                // or 0x848A for some drives.
                atapi = (words[0] == 0x848A) ||
                        ((words[0] & 0xFF) == 0x14 && ((words[0] >> 8) & 0xFF) == 0xEB);
            } else {
                // IDENTIFY 0xEC failed but the slot reported present: it is
                // likely an ATAPI device that only answers IDENTIFY PACKET.
                atapi = true;
            }
            if (atapi) {
                if (!identify(io, slave, 0xA1, words)) continue;
                d->kind = ATA_KIND_ATAPI;
                d->sectorSize = 2048;
            } else {
                d->kind = ATA_KIND_ATA;
                d->sectorSize = 512;
            }

            d->present  = 1;
            d->channel  = (u8)ch;
            d->slave    = slave;
            d->ioBase   = io;
            d->ctrlBase = ctrl;
            d->lba48    = (words[IDX_LBA48] & (1 << 10)) ? 1 : 0;
            decode_model(words, d->model);

            if (d->kind == ATA_KIND_ATA) {
                u64 lba28 = ((u64)words[IDX_LBA_SECTORS + 1] << 16) | words[IDX_LBA_SECTORS];
                u64 sectors = lba28;
                if (d->lba48) {
                    u64 hi = ((u64)words[IDX_LBA48_HI + 2] << 48) |
                             ((u64)words[IDX_LBA48_HI + 1] << 32) |
                             ((u64)words[IDX_LBA48_HI] << 16) |
                             words[IDX_LBA48_HI - 1];
                    if (hi > sectors) sectors = hi;
                }
                d->sectors = sectors;
            } else {
                d->sectors = 0; // filled on demand via READ CAPACITY
            }

            serial_printf("ATA: ch%d %s: %s (%u sectors, %s)\n",
                          ch, slave ? "slave" : "master", d->model,
                          (u32)d->sectors,
                          d->kind == ATA_KIND_ATAPI ? "ATAPI" : (d->lba48 ? "LBA48" : "LBA28"));
            ++g_count;
        }
    }

    // Legacy compatibility model: secondary master.
    memset(g_model, 0, sizeof(g_model));
    for (int i = 0; i < g_count; ++i)
        if (g_dev[i].channel == 1 && g_dev[i].slave == 0 && g_dev[i].kind == ATA_KIND_ATA) {
            strncpy(g_model, g_dev[i].model, 40);
            break;
        }
    return g_count;
}

int AtaDeviceCount() { return g_count; }
const AtaDevice* AtaDeviceAt(int index)
{
    if (index < 0 || index >= g_count) return 0;
    return &g_dev[index];
}

// ---- LBA28 / LBA48 data path ------------------------------------------------

static bool read_lba28(const AtaDevice* d, u64 lba, u32 count, u16* dst)
{
    u16 io = d->ioBase;
    u64 flags = irq_save();
    select_drive(io, d->slave, true);
    if (!wait_not_busy(io)) { irq_restore(flags); return false; }
    outb(io + 2, (u8)count);
    outb(io + 3, (u8)(lba & 0xFF));
    outb(io + 4, (u8)((lba >> 8) & 0xFF));
    outb(io + 5, (u8)((lba >> 16) & 0xFF));
    outb(io + 7, 0x20); // READ SECTORS
    bool ok = true;
    for (u32 s = 0; s < count; ++s) {
        if (!wait_drq(io)) { ok = false; break; }
        for (int w = 0; w < 256; ++w) dst[s * 256 + w] = inw(io);
    }
    irq_restore(flags);
    return ok;
}

static bool write_lba28(const AtaDevice* d, u64 lba, u32 count, const u16* src)
{
    u16 io = d->ioBase;
    u64 flags = irq_save();
    select_drive(io, d->slave, true);
    if (!wait_not_busy(io)) { irq_restore(flags); return false; }
    outb(io + 2, (u8)count);
    outb(io + 3, (u8)(lba & 0xFF));
    outb(io + 4, (u8)((lba >> 8) & 0xFF));
    outb(io + 5, (u8)((lba >> 16) & 0xFF));
    outb(io + 7, 0x30); // WRITE SECTORS
    bool ok = true;
    for (u32 s = 0; s < count; ++s) {
        if (!wait_drq(io)) { ok = false; break; }
        for (int w = 0; w < 256; ++w) outw(io, src[s * 256 + w]);
    }
    if (ok) { if (!wait_not_busy(io)) ok = false; } // flush
    irq_restore(flags);
    return ok;
}

static bool read_lba48(const AtaDevice* d, u64 lba, u32 count, u16* dst)
{
    u16 io = d->ioBase;
    u64 flags = irq_save();
    select_drive(io, d->slave, true);
    if (!wait_not_busy(io)) { irq_restore(flags); return false; }
    // Write high 4 bytes first (features, sector count, lba low/mid/high).
    outb(io + 2, 0);                       // features high
    outb(io + 3, (u8)((lba >> 24) & 0xFF));
    outb(io + 4, (u8)((lba >> 32) & 0xFF));
    outb(io + 5, (u8)((lba >> 40) & 0xFF));
    // Then low 4 bytes + command.
    outb(io + 2, (u8)count);
    outb(io + 3, (u8)(lba & 0xFF));
    outb(io + 4, (u8)((lba >> 8) & 0xFF));
    outb(io + 5, (u8)((lba >> 16) & 0xFF));
    outb(io + 7, 0x24); // READ SECTORS EXT
    bool ok = true;
    for (u32 s = 0; s < count; ++s) {
        if (!wait_drq(io)) { ok = false; break; }
        for (int w = 0; w < 256; ++w) dst[s * 256 + w] = inw(io);
    }
    irq_restore(flags);
    return ok;
}

static bool write_lba48(const AtaDevice* d, u64 lba, u32 count, const u16* src)
{
    u16 io = d->ioBase;
    u64 flags = irq_save();
    select_drive(io, d->slave, true);
    if (!wait_not_busy(io)) { irq_restore(flags); return false; }
    outb(io + 2, 0);
    outb(io + 3, (u8)((lba >> 24) & 0xFF));
    outb(io + 4, (u8)((lba >> 32) & 0xFF));
    outb(io + 5, (u8)((lba >> 40) & 0xFF));
    outb(io + 2, (u8)count);
    outb(io + 3, (u8)(lba & 0xFF));
    outb(io + 4, (u8)((lba >> 8) & 0xFF));
    outb(io + 5, (u8)((lba >> 16) & 0xFF));
    outb(io + 7, 0x34); // WRITE SECTORS EXT
    bool ok = true;
    for (u32 s = 0; s < count; ++s) {
        if (!wait_drq(io)) { ok = false; break; }
        for (int w = 0; w < 256; ++w) outw(io, src[s * 256 + w]);
    }
    if (ok && !wait_not_busy(io)) ok = false;
    irq_restore(flags);
    return ok;
}

bool AtaReadEx(int index, u64 lba, u32 count, void* buf)
{
    if (index < 0 || index >= g_count || !count || count > 128) return false;
    const AtaDevice* d = &g_dev[index];
    if (d->kind != ATA_KIND_ATA) return false;
    if (d->lba48) return read_lba48(d, lba, count, (u16*)buf);
    if (lba >= (1u << 28)) return false;
    return read_lba28(d, lba, count, (u16*)buf);
}

bool AtaWriteEx(int index, u64 lba, u32 count, const void* buf)
{
    if (index < 0 || index >= g_count || !count || count > 128) return false;
    const AtaDevice* d = &g_dev[index];
    if (d->kind != ATA_KIND_ATA) return false;
    if (d->lba48) return write_lba48(d, lba, count, (const u16*)buf);
    if (lba >= (1u << 28)) return false;
    return write_lba28(d, lba, count, (const u16*)buf);
}

// ---- ATAPI packet read (READ 10) --------------------------------------------

bool AtapiRead(int index, u64 lba, u32 count, void* buf)
{
    if (index < 0 || index >= g_count || !count) return false;
    const AtaDevice* d = &g_dev[index];
    if (d->kind != ATA_KIND_ATAPI) return false;
    u16 io = d->ioBase;
    u16* dst = (u16*)buf;
    u32 bytes = count * 2048;
    u64 flags = irq_save();

    select_drive(io, d->slave, false);
    // Clear a lingering ERR/ABORT left over from the 0xEC IDENTIFY attempt.
    outb(io + 1, 0);
    if (!wait_not_busy(io)) { irq_restore(flags); return false; }
    // Set packet size (12 bytes) and transfer mode PIO.
    outb(io + 2, 0);
    outb(io + 4, 12);           // CYL low = byte count low
    outb(io + 5, 0);            // CYL high
    outb(io + 7, 0xA0);         // PACKET command

    if (!wait_drq(io)) { irq_restore(flags); return false; }
    // READ(10) packet: opcode 0x28, LBA, transfer length, control.
    u8 pkt[12] = { 0x28, 0, (u8)(lba >> 24), (u8)(lba >> 16),
                   (u8)(lba >> 8), (u8)lba, 0, (u8)(count >> 8), (u8)count, 0, 0, 0 };
    // The 12-byte CDB must be written to the data port as 6 words (outw),
    // NOT 12 words -- writing 24 bytes corrupts the packet and ABORTs READ(10).
    for (int i = 0; i < 6; ++i)
        outw(io, (u16)pkt[i * 2] | ((u16)pkt[i * 2 + 1] << 8));

    // PIO data-out: each word transfer requires DRQ to be asserted.  Poll
    // before every word (ATAPI toggles DRQ for the duration of the block).
    bool ok = true;
    for (u32 b = 0; b < bytes; b += 2) {
        if (!wait_drq(io)) { ok = false; break; }
        dst[b / 2] = inw(io);
    }
    irq_restore(flags);
    return ok;
}

// ---- Backwards-compatible single-device API ---------------------------------

// The legacy NOVA-DATA disk was secondary master (index 2 in the old scheme).
static int legacy_index()
{
    for (int i = 0; i < g_count; ++i)
        if (g_dev[i].channel == 1 && g_dev[i].slave == 0 && g_dev[i].kind == ATA_KIND_ATA)
            return i;
    // Fall back to the first ATA disk.
    for (int i = 0; i < g_count; ++i)
        if (g_dev[i].kind == ATA_KIND_ATA) return i;
    return -1;
}

bool AtaInit()
{
    AtaEnumerate();
    int idx = legacy_index();
    if (idx < 0) {
        serial_printf("ATA: no ATA hard disk found\n");
        return false;
    }
    return true;
}

bool AtaReadSectors(u64 lba, u32 count, void* buffer)
{
    int idx = legacy_index();
    if (idx < 0) return false;
    return AtaReadEx(idx, lba, count, buffer);
}

bool AtaWriteSectors(u64 lba, u32 count, const void* buffer)
{
    int idx = legacy_index();
    if (idx < 0) return false;
    return AtaWriteEx(idx, lba, count, buffer);
}

const char* AtaDriveModel() { return g_model; }
