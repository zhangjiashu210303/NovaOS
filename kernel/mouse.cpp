#include "mouse.h"
#include "serial.h"

static volatile int g_x = 0;
static volatile int g_y = 0;
static volatile u8 g_buttons = 0;
static volatile u8 g_packet[3];
static volatile int g_index = 0;
static int g_width = 1920;
static int g_height = 1080;

static void mw_wait(bool data)
{
    for (volatile int i = 0; i < 100000; ++i) {
        u8 status = inb(0x64);
        if (data) {
            if (status & 1)
                return;
        } else if (!(status & 2)) {
            return;
        }
    }
}

static void write_aux(u8 value)
{
    mw_wait(false);
    outb(0x64, 0xD4);
    mw_wait(false);
    outb(0x60, value);
    // Consume the ACK (0xFA) from the auxiliary device.
    mw_wait(true);
    (void)inb(0x60);
}

void MouseInit(u32 screenWidth, u32 screenHeight)
{
    g_width = (int)screenWidth;
    g_height = (int)screenHeight;
    g_x = (int)screenWidth / 2;
    g_y = (int)screenHeight / 2;
    g_index = 0;

    while (inb(0x64) & 1)
        (void)inb(0x60);

    mw_wait(false);
    outb(0x64, 0xA8);                 // enable auxiliary device
    mw_wait(true);
    (void)inb(0x60);                  // ACK

    mw_wait(false);
    outb(0x64, 0x20);                 // read controller config
    mw_wait(true);
    u8 config = inb(0x60);
    mw_wait(false);
    outb(0x64, 0x60);                 // write controller config
    mw_wait(false);
    outb(0x60, (u8)((config | 0x03) & ~0x10)); // enable keyboard/mouse + IRQ12
    mw_wait(true);
    (void)inb(0x60);                  // ACK

    write_aux(0xF6);                  // set defaults
    write_aux(0xF4);                  // enable streaming

    // IRQ2 on the master PIC must stay unmasked, otherwise slave IRQ12
    // never reaches the CPU.  IdtInit already unmasks it (master mask 0xF8).
    outb(0xA1, 0xEF);
}

void MouseIrq()
{
    u8 byte = inb(0x60);
    if (g_index == 0 && !(byte & 0x08))
        return;                       // resynchronise on packet start
    g_packet[g_index++] = byte;
    if (g_index < 3)
        return;
    g_index = 0;

    u8 b0 = g_packet[0];
    int dx = (b0 & 0x10) ? (int)g_packet[1] - 256 : (int)g_packet[1];
    int dy = (b0 & 0x20) ? (int)g_packet[2] - 256 : (int)g_packet[2];
    g_buttons = (u8)(b0 & 0x07);

    int nx = g_x + dx;
    int ny = g_y - dy;                // mouse Y is up, screen Y is down
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx >= g_width) nx = g_width - 1;
    if (ny >= g_height) ny = g_height - 1;
    g_x = nx;
    g_y = ny;
}

bool MouseRead(int* x, int* y, u8* buttons)
{
    if (x) *x = g_x;
    if (y) *y = g_y;
    if (buttons) *buttons = g_buttons;
    return true;
}
