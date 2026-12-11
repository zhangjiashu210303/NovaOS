#include "floppy.h"
#include "serial.h"

// 82077AA floppy controller driver (PIO / non-DMA mode).
//
// The controller is polled (no IRQ handler dependency): we wait for RQM/DRQ
// on the main status register before each byte.  This is slower than DMA but
// robust and sufficient for a 1.44 MB disk in QEMU.

enum {
    FDC_SRA   = 0x3F0,   // status A (read)
    FDC_DOR   = 0x3F2,   // digital output register (write)
    FDC_MSR   = 0x3F4,   // main status register (read)
    FDC_DATA  = 0x3F5,   // data fifo (r/w)
    FDC_DIR   = 0x3F7,   // digital input register (read)
    FDC_CCR   = 0x3F7,   // configuration control (write)
};

// MSR bits
#define MSR_RQM   0x80
#define MSR_DIO   0x40
#define MSR_BUSY  0x10

static FloppyInfo g_info;

static u8 cmos_read(u8 reg)
{
    outb(0x70, (u8)(reg | 0x80));
    return inb(0x71);
}

static void delay(u32 n) { for (u32 i = 0; i < n; ++i) io_wait(); }

// Wait until the controller is ready to accept/read a data byte.
// `for_read` = true when we expect DIO=1 (controller -> CPU).
static bool wait_rqm(bool for_read)
{
    for (u32 i = 0; i < 2000000; ++i) {
        u8 msr = inb(FDC_MSR);
        if ((msr & MSR_RQM) && !(msr & MSR_BUSY)) {
            if (for_read) {
                if (msr & MSR_DIO) return true;
            } else {
                if (!(msr & MSR_DIO)) return true;
            }
        }
    }
    return false;
}

// Send a command byte/parameter to the FIFO.
static bool fdc_out(u8 value)
{
    if (!wait_rqm(false)) return false;
    outb(FDC_DATA, value);
    return true;
}

// Read a result/status byte from the FIFO.
static bool fdc_in(u8* out)
{
    if (!wait_rqm(true)) return false;
    *out = inb(FDC_DATA);
    return true;
}

// Drain the FIFO after a command (read ST0/ST1/ST2, cyl, head, sector, bps).
static void drain_result()
{
    // In PIO mode a read/write command returns 7 result bytes.
    for (int i = 0; i < 7; ++i) {
        u8 v;
        if (!fdc_in(&v)) break;
    }
}

// Compute CHS for a 1.44MB disk: 80 cylinders, 2 heads, 18 sectors/track.
static void lba_to_chs(u64 lba, u8* c, u8* h, u8* s)
{
    *c = (u8)(lba / (18 * 2));
    u8 temp = (u8)(lba % (18 * 2));
    *h = (u8)(temp / 18);
    *s = (u8)(temp % 18 + 1);
}

static bool motor_on()
{
    // Drive 0, motor on, DMA disabled (bit 3), reset released.
    outb(FDC_DOR, 0x0C);
    delay(100000);   // ~ motor spin-up
    return true;
}

static void motor_off()
{
    outb(FDC_DOR, 0x08);
}

int FloppyInit()
{
    memset(&g_info, 0, sizeof(g_info));
    u8 type = cmos_read(0x10);
    u8 type2 = (u8)(type >> 4);
    g_info.type = type;
    // Type 4 = 1.44 MB (3.5").  Type 6/7 = 720K/1.44M variants.
    if (type == 0x04 || type == 0x06 || type == 0x07 || type2 == 0x04) {
        g_info.present = 1;
        g_info.sectors = 2880;
        serial_printf("FDC: floppy type=%02X (1.44MB, 2880 sectors)\n", type);
        motor_on();
        motor_off();
    } else {
        serial_printf("FDC: no supported floppy (CMOS type=%02X)\n", type);
    }
    return g_info.present ? 1 : 0;
}

const FloppyInfo* FloppyInfoGet() { return &g_info; }

// Read sectors using READ DATA command (0xE6) in PIO mode.
static bool floppy_read_raw(u8 c, u8 h, u8 s, u8 count, u8* buf)
{
    motor_on();
    // Command: 0xE6 = read data, MT=1 MFM=1 SK=0; then drive/head; C; H; S;
    //          bps=2 (512), EOT, GPL, DTL.
    bool ok = fdc_out(0xE6);
    ok &= fdc_out((u8)(0x00 | (h & 0x04) >> 2)); // drive 0, head high bit
    ok &= fdc_out(c);
    ok &= fdc_out(h);
    ok &= fdc_out(s);
    ok &= fdc_out(2);        // bytes per sector code: 2 => 512
    ok &= fdc_out(s + count - 1 > 18 ? 18 : (u8)(s + count - 1));
    ok &= fdc_out(0x1B);     // gap length
    ok &= fdc_out(0xFF);     // data length
    if (!ok) { motor_off(); return false; }

    u16 words = count * 256;
    for (u16 i = 0; i < words; ++i) {
        u8 lo, hi;
        if (!fdc_in(&lo) || !fdc_in(&hi)) { motor_off(); return false; }
        buf[i * 2] = lo;
        buf[i * 2 + 1] = hi;
    }
    drain_result();
    motor_off();
    return true;
}

// Write sectors using WRITE DATA command (0xEA).
static bool floppy_write_raw(u8 c, u8 h, u8 s, u8 count, const u8* buf)
{
    motor_on();
    bool ok = fdc_out(0xEA);
    ok &= fdc_out((u8)((h & 0x04) >> 2));
    ok &= fdc_out(c);
    ok &= fdc_out(h);
    ok &= fdc_out(s);
    ok &= fdc_out(2);
    ok &= fdc_out(s + count - 1 > 18 ? 18 : (u8)(s + count - 1));
    ok &= fdc_out(0x1B);
    ok &= fdc_out(0xFF);
    if (!ok) { motor_off(); return false; }

    u16 words = count * 256;
    for (u16 i = 0; i < words; ++i) {
        if (!wait_rqm(false)) { motor_off(); return false; }
        outb(FDC_DATA, buf[i * 2]);
        if (!wait_rqm(false)) { motor_off(); return false; }
        outb(FDC_DATA, buf[i * 2 + 1]);
    }
    drain_result();
    motor_off();
    return true;
}

bool FloppyRead(u64 lba, u32 count, void* buf)
{
    if (!g_info.present) return false;
    u8* out = (u8*)buf;
    for (u32 i = 0; i < count; ++i) {
        u8 c, h, s;
        lba_to_chs(lba + i, &c, &h, &s);
        if (!floppy_read_raw(c, h, s, 1, out + i * 512)) return false;
    }
    return true;
}

bool FloppyWrite(u64 lba, u32 count, const void* buf)
{
    if (!g_info.present) return false;
    const u8* in = (const u8*)buf;
    for (u32 i = 0; i < count; ++i) {
        u8 c, h, s;
        lba_to_chs(lba + i, &c, &h, &s);
        if (!floppy_write_raw(c, h, s, 1, in + i * 512)) return false;
    }
    return true;
}
