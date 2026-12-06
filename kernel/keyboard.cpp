#include "keyboard.h"
#include "serial.h"

static char g_ring[256];
static volatile u32 g_head = 0;
static volatile u32 g_tail = 0;
static volatile bool g_shift = false;
static volatile bool g_ctrl = false;
static volatile bool g_alt = false;
static volatile u8 g_debugCodes[8];
static volatile int g_debugIndex = 0;

static void push_char(char c)
{
    if (!c)
        return;
    u32 next = (g_head + 1) & 255;
    if (next != g_tail) {
        g_ring[g_head] = c;
        g_head = next;
    }
}

/* ---------------- scancode set 1 (XT) ---------------- */
static char set1_char(u8 code, bool shift)
{
    switch (code) {
    case 1:  return 27;
    case 2:  return shift ? '!' : '1';
    case 3:  return shift ? '@' : '2';
    case 4:  return shift ? '#' : '3';
    case 5:  return shift ? '$' : '4';
    case 6:  return shift ? '%' : '5';
    case 7:  return shift ? '^' : '6';
    case 8:  return shift ? '&' : '7';
    case 9:  return shift ? '*' : '8';
    case 10: return shift ? '(' : '9';
    case 11: return shift ? ')' : '0';
    case 12: return shift ? '_' : '-';
    case 13: return shift ? '+' : '=';
    case 14: return '\b';
    case 15: return '\t';
    case 16: return shift ? 'Q' : 'q';
    case 17: return shift ? 'W' : 'w';
    case 18: return shift ? 'E' : 'e';
    case 19: return shift ? 'R' : 'r';
    case 20: return shift ? 'T' : 't';
    case 21: return shift ? 'Y' : 'y';
    case 22: return shift ? 'U' : 'u';
    case 23: return shift ? 'I' : 'i';
    case 24: return shift ? 'O' : 'o';
    case 25: return shift ? 'P' : 'p';
    case 26: return shift ? '{' : '[';
    case 27: return shift ? '}' : ']';
    case 28: return '\n';
    case 30: return shift ? 'A' : 'a';
    case 31: return shift ? 'S' : 's';
    case 32: return shift ? 'D' : 'd';
    case 33: return shift ? 'F' : 'f';
    case 34: return shift ? 'G' : 'g';
    case 35: return shift ? 'H' : 'h';
    case 36: return shift ? 'J' : 'j';
    case 37: return shift ? 'K' : 'k';
    case 38: return shift ? 'L' : 'l';
    case 39: return shift ? ':' : ';';
    case 40: return shift ? '"' : '\'';
    case 41: return shift ? '~' : '`';
    case 43: return shift ? '|' : '\\';
    case 44: return shift ? 'Z' : 'z';
    case 45: return shift ? 'X' : 'x';
    case 46: return shift ? 'C' : 'c';
    case 47: return shift ? 'V' : 'v';
    case 48: return shift ? 'B' : 'b';
    case 49: return shift ? 'N' : 'n';
    case 50: return shift ? 'M' : 'm';
    case 51: return shift ? '<' : ',';
    case 52: return shift ? '>' : '.';
    case 53: return shift ? '?' : '/';
    case 55: return '*';
    case 57: return ' ';
    case 71: return '7';
    case 72: return '8';
    case 73: return '9';
    case 74: return '-';
    case 75: return '4';
    case 76: return '5';
    case 77: return '6';
    case 78: return '+';
    case 79: return '1';
    case 80: return '2';
    case 81: return '3';
    case 82: return '0';
    case 83: return '.';
    default: return 0;
    }
}

static void kbc_wait(bool waitForData)
{
    for (volatile int i = 0; i < 200000; ++i) {
        u8 status = inb(0x64);
        if (waitForData) {
            if (status & 1)
                return;
        } else if (!(status & 2)) {
            return;
        }
    }
}

static u8 read_byte()
{
    kbc_wait(true);
    return inb(0x60);
}

void KeyboardInit()
{
    g_head = 0;
    g_tail = 0;
    g_shift = false;
    g_ctrl = false;
    g_alt = false;

    kbc_wait(false);
    outb(0x64, 0xAE);                 // enable keyboard port
    kbc_wait(false);
    while (inb(0x64) & 1)
        (void)inb(0x60);

    // Leave the keyboard in its native set 2 and let the i8042 controller
    // translate to set 1.  Forcing the device to set 1 while translation is
    // enabled makes the controller translate twice and produces garbage.
    kbc_wait(false);
    outb(0x64, 0x20);                 // read controller config byte
    u8 cfg = read_byte();
    cfg |= 0x40;                      // bit 6: translate set 2 -> set 1
    cfg &= (u8)~0x10;                 // bit 4: keyboard clock enabled
    kbc_wait(false);
    outb(0x64, 0x60);                 // write config byte
    kbc_wait(false);
    outb(0x60, cfg);
    serial_printf("Keyboard: set 2 device, controller translation on\n");

    while (inb(0x64) & 1)
        (void)inb(0x60);
}

void KeyboardIrq()
{
    u8 sc = inb(0x60);
    g_debugCodes[g_debugIndex & 7] = sc;
    ++g_debugIndex;

    // QEMU's PS/2 keyboard emits set-1 make codes.  Ignore controller
    // handshake bytes; never auto-switch decoders based on stray 0xF0.
    if (sc == 0xFA || sc == 0xFC || sc == 0xFD || sc == 0xF0)
        return;

    bool down = (sc & 0x80) == 0;
    u8 code = (u8)(sc & 0x7F);
    if (code == 0x2A || code == 0x36) {
        g_shift = down;
        return;
    }
    if (code == 0x1D) { g_ctrl = down; return; }   // Ctrl (make/break via down)
    if (code == 0x38) { g_alt = down; return; }    // Alt
    if (!down)
        return;
    push_char(set1_char(code, g_shift));
}

int KeyboardGetChar()
{
    if (g_head == g_tail)
        return -1;
    char c = g_ring[g_tail];
    g_tail = (g_tail + 1) & 255;
    return (unsigned char)c;
}

bool KeyboardAvailable() { return g_head != g_tail; }
bool KeyboardCtrl() { return g_ctrl; }
bool KeyboardAlt()  { return g_alt; }
u8 KeyboardDebugCode(int index)
{
    if (index < 0 || index >= 8)
        return 0;
    return g_debugCodes[(g_debugIndex + index) & 7];
}
