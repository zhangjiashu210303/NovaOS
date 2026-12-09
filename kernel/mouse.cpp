#include "mouse.h"
#include "serial.h"
#include "virtio.h"

// A standard white arrow pointer with a dark outline, 64x64 ARGB8888
// (0xAARRGGBB), matching QEMU/virtio-gpu's fixed 64x64 ARGB cursor format.
// This is cursor *data* only; the command protocol lives in virtio.cpp and
// mirrors rcore-os/virtio-drivers + Linux virtgpu_cursor.
static void build_arrow_cursor(u32* out, u32 size)
{
    for (u32 y = 0; y < size; ++y)
        for (u32 x = 0; x < size; ++x)
            out[(usize)y * size + x] = 0;              // fully transparent

    // Arrow polygon in a 0..21 grid, drawn as black outline + white fill by a
    // simple scanline test (y from 1, widening to the tail).
    for (u32 gy = 1; gy < 21; ++gy) {
        // left/right edge of the arrow body at this row
        int left  = (int)(gy * 0.55f);
        int right = 2 + (int)(gy * 0.55f);
        if (right > 20) right = 20;
        for (int gx = left; gx <= right; ++gx) {
            bool edge = (gx <= left + 1 || gx >= right - 1 || gy >= 17);
            u32 c = edge ? 0xFF000000u : 0xFFFFFFFFu;   // black outline / white
            // Map the 22x22 glyph into the top-left of the 64x64 cursor.
            u32 px = (u32)gx * size / 22;
            u32 py = (u32)gy * size / 22;
            if (px < size && py < size)
                out[(usize)py * size + px] = c;
        }
    }
    // Tail stripe below the body.
    for (u32 gy = 17; gy < 24; ++gy) {
        u32 py = gy * size / 24;
        if (py >= size) break;
        for (int t = -2; t <= 2; ++t) {
            int px = 2 + t;
            if (px >= 0 && (u32)px < size)
                out[(usize)py * size + (u32)px] = 0xFF000000u;
        }
    }
}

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

    // Hardware cursor on virtio-gpu: upload the ARGB bitmap once.  The legacy
    // PS/2 mouse is still authoritative for position; virtio-gpu just draws
    // the pointer so we do not have to repaint it in the framebuffer.
    if (VirtioGpuReady()) {
        u32 arrow[64 * 64];
        build_arrow_cursor(arrow, 64);
        if (VirtioGpuSetupCursor(arrow, 64)) {
            VirtioGpuMoveCursor(g_x, g_y);
            serial_printf("Mouse: virtio-gpu hardware cursor installed\n");
        }
    }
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

    // Move the virtio-gpu hardware cursor to match the PS/2 position.
    if (VirtioGpuReady())
        VirtioGpuMoveCursor(g_x, g_y);
}

bool MouseRead(int* x, int* y, u8* buttons)
{
    if (x) *x = g_x;
    if (y) *y = g_y;
    if (buttons) *buttons = g_buttons;
    return true;
}
