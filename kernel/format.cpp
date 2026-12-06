#include "format.h"
#include <stdarg.h>

namespace {

struct Sink {
    char* out;
    usize cap;
    usize pos;
};

void put(Sink& s, char c)
{
    if (s.pos + 1 < s.cap)
        s.out[s.pos] = c;
    ++s.pos;
}

void puts(Sink& s, const char* str)
{
    if (!str) str = "(null)";
    while (*str)
        put(s, *str++);
}

void put_number(Sink& s, u64 value, unsigned base, bool upper, int width, char pad)
{
    char tmp[32];
    int n = 0;
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (value == 0) {
        tmp[n++] = '0';
    } else {
        while (value) {
            tmp[n++] = digits[value % base];
            value /= base;
        }
    }
    for (int i = n; i < width; ++i)
        put(s, pad);
    while (n--)
        put(s, tmp[n]);
}

} // namespace

usize format_va(char* out, usize cap, const char* fmt, va_list ap)
{
    Sink s{out, cap, 0};
    while (*fmt) {
        if (*fmt != '%') {
            put(s, *fmt++);
            continue;
        }
        ++fmt;
        char pad = ' ';
        bool left = false;
        if (*fmt == '-') {
            left = true;
            ++fmt;
        }
        if (*fmt == '0') {
            pad = '0';
            ++fmt;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            ++fmt;
        }
        bool is_long = false;
        if (*fmt == 'l') {
            is_long = true;
            ++fmt;
            if (*fmt == 'l') ++fmt;
        }
        char c = *fmt++;
        switch (c) {
        case 's': {
            const char* str = va_arg(ap, const char*);
            if (!str) str = "(null)";
            usize len = 0;
            while (str[len])
                ++len;
            if (!left)
                for (int i = (int)len; i < width; ++i)
                    put(s, ' ');
            puts(s, str);
            if (left)
                for (int i = (int)len; i < width; ++i)
                    put(s, ' ');
            break;
        }
        case 'c':
            put(s, (char)va_arg(ap, int));
            break;
        case 'd': {
            i64 v = is_long ? va_arg(ap, i64) : (i64)va_arg(ap, int);
            if (v < 0) {
                put(s, '-');
                put_number(s, (u64)(-v), 10, false, width > 0 ? width - 1 : 0, pad);
            } else {
                put_number(s, (u64)v, 10, false, width, pad);
            }
            break;
        }
        case 'u': {
            u64 v = is_long ? va_arg(ap, u64) : (u64)va_arg(ap, unsigned int);
            put_number(s, v, 10, false, width, pad);
            break;
        }
        case 'x': {
            u64 v = is_long ? va_arg(ap, u64) : (u64)va_arg(ap, unsigned int);
            put_number(s, v, 16, false, width, pad);
            break;
        }
        case 'X': {
            u64 v = is_long ? va_arg(ap, u64) : (u64)va_arg(ap, unsigned int);
            put_number(s, v, 16, true, width, pad);
            break;
        }
        case 'p': {
            u64 v = va_arg(ap, u64);
            puts(s, "0x");
            put_number(s, v, 16, false, 16, '0');
            break;
        }
        case '%':
            put(s, '%');
            break;
        default:
            put(s, '%');
            put(s, c);
            break;
        }
    }
    if (cap) {
        usize end = s.pos < cap ? s.pos : cap - 1;
        out[end] = 0;
    }
    return s.pos;
}

usize format(char* out, usize cap, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    usize n = format_va(out, cap, fmt, ap);
    va_end(ap);
    return n;
}
