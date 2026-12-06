#pragma once

#include "types.h"

void serial_init();
void serial_putc(char c);
void serial_puts(const char* s);
void serial_printf(const char* fmt, ...);
