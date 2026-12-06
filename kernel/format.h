#pragma once

#include "types.h"
#include <stdarg.h>

// Tiny freestanding formatter.  Supports %s %c %d %u %x %X %p %llu %lld
// and a zero/space padded width such as %02u.
usize format_va(char* out, usize cap, const char* fmt, va_list ap);
usize format(char* out, usize cap, const char* fmt, ...);
