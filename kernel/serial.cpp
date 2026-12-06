#include "serial.h"
#include "format.h"
#include <stdarg.h>

static const u16 COM1 = 0x3F8;

void serial_init()
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x01);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}

void serial_putc(char c)
{
    for (int i = 0; i < 100000; ++i) {
        if (inb(COM1 + 5) & 0x20)
            break;
    }
    outb(COM1, (u8)c);
}

void serial_puts(const char* s)
{
    while (s && *s) {
        if (*s == '\n')
            serial_putc('\r');
        serial_putc(*s++);
    }
}

void serial_printf(const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    format_va(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    serial_puts(buf);
}
