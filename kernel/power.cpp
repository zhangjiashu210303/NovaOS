#include "power.h"
#include "serial.h"

// ---------------------------------------------------------------------------
// ACPI power management
//
// The old implementation only poked QEMU's fixed shutdown port, so on real
// hardware "poweroff" just halted forever.  This walks the ACPI tables
// (RSDP -> RSDT/XSDT -> FADT), reads the real PM1 control block and SLP_TYPa
// value from the DSDT, and performs the architecture-defined S5 transition.
// The QEMU ports remain as a fallback.
// ---------------------------------------------------------------------------
static inline u8  phys8(u64 p)  { return *(volatile u8*)(usize)p; }
static inline u16 phys16(u64 p) { return *(volatile u16*)(usize)p; }
static inline u32 phys32(u64 p) { return *(volatile u32*)(usize)p; }
static inline u64 phys64(u64 p) { return *(volatile u64*)(usize)p; }

static bool sig4(u64 p, const char* s)
{
    return phys8(p) == (u8)s[0] && phys8(p + 1) == (u8)s[1] &&
           phys8(p + 2) == (u8)s[2] && phys8(p + 3) == (u8)s[3];
}

static u64 g_savedRsdp = 0;

void PowerSetRsdp(u64 rsdp)
{
    g_savedRsdp = rsdp;
}

u64 PowerGetRsdp()
{
    return g_savedRsdp;
}

static u64 find_rsdp()
{
    if (g_savedRsdp) {
        u64 p = g_savedRsdp;
        if (phys8(p) == 'R' && phys8(p + 1) == 'S' &&
            phys8(p + 2) == 'D' && phys8(p + 3) == ' ' &&
            phys8(p + 4) == 'P' && phys8(p + 5) == 'T' &&
            phys8(p + 6) == 'R' && phys8(p + 7) == ' ')
            return p;
    }
    // Search the EBDA and the top of the BIOS ROM area in 16-byte steps.
    static const u64 ranges[][2] = {
        { 0x00080000ULL, 0x000A0000ULL },
        { 0x000E0000ULL, 0x00100000ULL },
    };
    for (int r = 0; r < 2; ++r) {
        for (u64 p = ranges[r][0]; p + 20 <= ranges[r][1]; p += 16) {
            if (phys8(p) != 'R' || phys8(p + 1) != 'S' ||
                phys8(p + 2) != 'D' || phys8(p + 3) != ' ')
                continue;
            if (phys8(p + 4) != 'P' || phys8(p + 5) != 'T' ||
                phys8(p + 6) != 'R' || phys8(p + 7) != ' ')
                continue;
            u8 sum = 0;
            for (int i = 0; i < 20; ++i)
                sum = (u8)(sum + phys8(p + i));
            if (sum == 0)
                return p;
        }
    }
    return 0;
}

static u32 find_s5_type(u64 dsdt)
{
    if (!dsdt || !sig4(dsdt, "DSDT"))
        return 5;
    u32 len = phys32(dsdt + 4);
    if (len < 40 || len > (4u << 20))
        return 5;

    for (u32 i = 0; i + 8 < len; ++i) {
        u64 p = dsdt + i;
        if (phys8(p) != '_' || phys8(p + 1) != 'S' ||
            phys8(p + 2) != '5' || phys8(p + 3) != '_')
            continue;
        // Look for the PackageOp that follows the _S5_ name.
        for (u32 j = i + 4; j < i + 16 && j + 2 < len; ++j) {
            u64 q = dsdt + j;
            if (phys8(q) != 0x12)
                continue;
            u32 k = j + 1;
            u8 lead = phys8(dsdt + k++);
            k += (u32)(lead >> 6);          // PkgLength continuation bytes
            ++k;                             // NumElements
            if (k + 2 >= len)
                break;
            u8 op = phys8(dsdt + k);
            if (op == 0x0A)
                return phys8(dsdt + k + 1);
            if (op == 0x0B)
                return phys16(dsdt + k + 1);
            return op;                       // small integer encoded inline
        }
    }
    return 5;                                // the common SLP_TYPa
}

static void acpi_enable_sci(u64 fadt, u16 pm1aCnt)
{
    u8 smi = phys8(fadt + 0x30);
    u8 enable = phys8(fadt + 0x34);
    if (!smi || !enable)
        return;
    u16 val = inw(pm1aCnt);
    if (val & 0x0001)                        // SCI_EN already set
        return;
    outb(smi, enable);
    for (int i = 0; i < 100000; ++i) {
        io_wait();
        if (inw(pm1aCnt) & 0x0001)
            break;
    }
}

static bool acpi_shutdown_from(u64 fadt)
{
    if (!fadt || !sig4(fadt, "FACP"))
        return false;

    u16 pm1aCnt = (u16)phys32(fadt + 0x40);
    u16 pm1bCnt = (u16)phys32(fadt + 0x44);
    u8  cntLen = phys8(fadt + 0x59);
    if (!cntLen)
        cntLen = 2;
    if (!pm1aCnt)
        return false;

    u32 s5 = find_s5_type((u64)phys32(fadt + 0x28));
    if (s5 > 7)
        s5 = 5;

    acpi_enable_sci(fadt, pm1aCnt);

    u16 val = inw(pm1aCnt);
    u16 sleep = (u16)((val & ~(u16)(7u << 10)) | ((u16)(s5 & 7) << 10) | (1u << 13));
    serial_printf("Power: ACPI FADT=%p PM1a=%04X PM1b=%04X len=%u S5=%u val=%04X\n",
                  (void*)(usize)fadt, pm1aCnt, pm1bCnt, cntLen, s5, val);

    if (cntLen >= 2) {
        outw(pm1aCnt, sleep);
        if (pm1bCnt)
            outw(pm1bCnt, sleep);
    } else {
        outb(pm1aCnt, (u8)sleep);
        if (pm1bCnt)
            outb(pm1bCnt, (u8)sleep);
    }
    return true;
}

static bool acpi_shutdown()
{
    u64 rsdp = find_rsdp();
    if (!rsdp) {
        serial_printf("Power: no RSDP found\n");
        return false;
    }
    u8 rev = phys8(rsdp + 15);
    u64 root = 0;
    bool xsdt = false;
    if (rev >= 2) {
        root = phys64(rsdp + 24);
        if (root)
            xsdt = true;
    }
    if (!root)
        root = (u64)phys32(rsdp + 16);
    if (!root)
        return false;

    if (!sig4(root, xsdt ? "XSDT" : "RSDT")) {
        if (sig4(root, "XSDT")) xsdt = true;
        else if (sig4(root, "RSDT")) xsdt = false;
        else return false;
    }

    u32 len = phys32(root + 4);
    if (len < 36 || len > (4u << 20))
        return false;
    u32 entrySize = xsdt ? 8 : 4;
    u32 count = (len - 36) / entrySize;
    for (u32 i = 0; i < count; ++i) {
        u64 ent = root + 36 + (u64)i * entrySize;
        u64 tbl = xsdt ? phys64(ent) : (u64)phys32(ent);
        if (tbl && sig4(tbl, "FACP")) {
            if (acpi_shutdown_from(tbl))
                return true;
        }
    }
    serial_printf("Power: no usable FACP table\n");
    return false;
}

void PowerShutdown()
{
    serial_printf("Power: shutdown requested\n");
    if (acpi_shutdown()) {
        // Give the platform a moment to drop power, then keep the CPU parked.
        for (volatile int i = 0; i < 200000; ++i)
            io_wait();
    }

    // Emulator / chipset specific fallbacks.
    outw(0x604, 0x2000);                 // QEMU (ACPI PM1a on ICH9)
    outw(0xB004, 0x2000);                // older QEMU / Bochs
    outw(0x4004, 0x3400);                // VirtualBox
    for (;;)
        cpu_halt();
}

void PowerReboot()
{
    serial_printf("Power: reset requested\n");
    outb(0x64, 0xFE);                 // pulse CPU reset via keyboard controller
    for (volatile int i = 0; i < 100000; ++i)
        io_wait();
    // Fallback: triple fault by loading an invalid IDT.
    u64 bad[2] = { 0, 0 };
    idt_load(bad);
    for (;;)
        cpu_halt();
}
